// SPDX-License-Identifier: MIT
/*
 * Local speed test server for the Signal tab of the WiFiman app.
 *
 * The app looks for this service on TCP port 8901 of the phone's default
 * gateway. docs/PROTOCOL.md describes the requests.
 *
 * One process per connection, so several streams can use several cores.
 * Downloads are sent with sendfile() from memory, uploads are dropped in the
 * kernel. Nothing is read from or written to flash.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/sendfile.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#ifndef VERSION
#define VERSION "dev"
#endif

#define DATA_SIZE	(1024 * 1024)
#define HEAD_MAX	8192
#define DEFAULT_PORT	8901
#define MAX_LISTEN	32
#define MAX_CLIENTS	256
#define MAX_TRANSFER	(1LL << 40)
#define IDLE_SECONDS	15
#define TEST_PREFIX	"/speedtest/lan"	/* the app asks for /hello without it */
#define MAX_UNKNOWN	20	/* logged requests for other paths */

struct stats {
	_Atomic uint64_t sent;
	_Atomic uint64_t received;
	_Atomic uint64_t tests;
	_Atomic uint64_t unknown;
};

struct conn {
	int fd;
	size_t len;		/* bytes in buf */
	char buf[HEAD_MAX + 1];
};

struct request {
	char method[8];
	char path[64];
	char query[256];
	long long length;	/* -1: no Content-Length */
	int chunked;
	int close;
	int expect;
};

static struct stats *stats;
static int data_fd = -1;
static char *data;
static pid_t children[MAX_CLIENTS];
static int child_count;
static volatile sig_atomic_t stopping;

static void die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsyslog(LOG_ERR, fmt, ap);
	va_end(ap);
	exit(1);
}

static void on_stop(int sig)
{
	(void)sig;
	stopping = 1;
}

static void on_child(int sig)
{
	(void)sig;	/* only here so that poll() returns */
}

/* ---- connection ---------------------------------------------------------- */

static int send_all(int fd, const char *p, size_t n)
{
	while (n) {
		ssize_t r = send(fd, p, n, MSG_NOSIGNAL);

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return -1;
		p += r;
		n -= (size_t)r;
	}
	return 0;
}

static int reply(int fd, const char *status, const char *type, const char *body, int close_it)
{
	char out[512];
	int n = snprintf(out, sizeof(out),
			 "HTTP/1.1 %s\r\n"
			 "Cache-Control: no-cache\r\n"
			 "Content-Type: %s\r\n"
			 "Content-Length: %zu\r\n"
			 "%s\r\n%s",
			 status, type, strlen(body), close_it ? "Connection: close\r\n" : "", body);

	return n > 0 && (size_t)n < sizeof(out) ? send_all(fd, out, (size_t)n) : -1;
}

/* Read more input into the buffer. 0 = the other side closed or went quiet. */
static int fill(struct conn *c)
{
	ssize_t r;

	if (c->len >= HEAD_MAX)
		return 0;
	do
		r = recv(c->fd, c->buf + c->len, HEAD_MAX - c->len, 0);
	while (r < 0 && errno == EINTR);
	if (r <= 0)
		return 0;
	c->len += (size_t)r;
	c->buf[c->len] = 0;
	return 1;
}

static void consume(struct conn *c, size_t n)
{
	c->len -= n;
	memmove(c->buf, c->buf + n, c->len);
	c->buf[c->len] = 0;
}

/* Drop n bytes of body. n < 0 drops everything until the other side closes. */
static int discard(struct conn *c, long long n)
{
	static char scratch[65536];
	long long have = (long long)c->len;

	if (n >= 0 && have > n)
		have = n;
	consume(c, (size_t)have);
	atomic_fetch_add(&stats->received, (uint64_t)have);
	if (n >= 0)
		n -= have;

	while (n) {
		size_t want = n > 0 && n < (1 << 20) ? (size_t)n : (1 << 20);
		/* MSG_TRUNC on TCP drops the data without copying it. */
		ssize_t r = recv(c->fd, NULL, want, MSG_TRUNC);

		if (r < 0 && errno == EFAULT)
			r = recv(c->fd, scratch, want < sizeof(scratch) ? want : sizeof(scratch), 0);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return n < 0 && r == 0 ? 0 : -1;
		atomic_fetch_add(&stats->received, (uint64_t)r);
		if (n > 0)
			n -= r;
	}
	return 0;
}

static char *read_line(struct conn *c)
{
	char *end;

	while (!(end = strstr(c->buf, "\r\n")))
		if (!fill(c))
			return NULL;
	*end = 0;
	return c->buf;
}

static int discard_chunked(struct conn *c)
{
	for (;;) {
		char *line = read_line(c), *stop;
		size_t used;
		unsigned long long n;

		if (!line)
			return -1;
		used = strlen(line) + 2;
		errno = 0;
		n = strtoull(line, &stop, 16);
		if (errno || stop == line || *line == '-' || *line == '+' || n > MAX_TRANSFER)
			return -1;
		consume(c, used);
		if (!n)
			break;
		if (discard(c, (long long)n))
			return -1;
		line = read_line(c);
		if (!line || *line)
			return -1;
		consume(c, 2);
	}
	for (;;) {		/* trailers */
		char *line = read_line(c);
		size_t used;

		if (!line)
			return -1;
		used = strlen(line) + 2;
		consume(c, used);
		if (used == 2)
			return 0;
	}
}

static int send_download(int fd, long long size)
{
	char head[256];
	int n = snprintf(head, sizeof(head),
			 "HTTP/1.1 200 OK\r\n"
			 "Cache-Control: no-cache\r\n"
			 "Content-Type: application/octet-stream\r\n"
			 "Content-Length: %lld\r\n\r\n", size);
	int copy = data_fd < 0;

	if (send(fd, head, (size_t)n, MSG_NOSIGNAL | (size ? MSG_MORE : 0)) != n)
		return -1;
	while (size) {
		off_t off = 0;
		size_t want = size < DATA_SIZE ? (size_t)size : DATA_SIZE;
		ssize_t r = copy ? send(fd, data, want, MSG_NOSIGNAL) : sendfile(fd, data_fd, &off, want);

		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 && !copy && (errno == EINVAL || errno == ENOSYS)) {
			copy = 1;
			continue;
		}
		if (r <= 0)
			return -1;
		atomic_fetch_add(&stats->sent, (uint64_t)r);
		size -= r;
	}
	return 0;
}

static int parse_length(const char *s, long long *out)
{
	char *end;

	if (*s < '0' || *s > '9')
		return -1;
	errno = 0;
	*out = strtoll(s, &end, 10);
	return errno || *end || *out > MAX_TRANSFER ? -1 : 0;
}

static int parse_head(char *head, struct request *q)
{
	char *line, *save = NULL, *target, *version, *query;

	memset(q, 0, sizeof(*q));
	q->length = -1;

	line = strtok_r(head, "\r\n", &save);
	if (!line || !(target = strchr(line, ' ')))
		return -1;
	*target++ = 0;
	if (!(version = strchr(target, ' ')))
		return -1;
	*version++ = 0;
	if (strncmp(version, "HTTP/1.", 7))
		return -1;
	q->close = !strcmp(version, "HTTP/1.0");
	if (!strncmp(target, TEST_PREFIX "/", sizeof(TEST_PREFIX)))
		target += sizeof(TEST_PREFIX) - 1;
	if ((query = strchr(target, '?')))
		*query++ = 0;
	if (strlen(line) >= sizeof(q->method) || strlen(target) >= sizeof(q->path) ||
	    (query && strlen(query) >= sizeof(q->query)))
		return -1;
	strcpy(q->method, line);
	strcpy(q->path, target);
	if (query)
		strcpy(q->query, query);

	while ((line = strtok_r(NULL, "\r\n", &save))) {
		char *value = strchr(line, ':'), *end;

		if (!value)
			return -1;
		*value++ = 0;
		value += strspn(value, " \t");
		end = value + strlen(value);
		while (end > value && (end[-1] == ' ' || end[-1] == '\t'))
			*--end = 0;
		if (!strcasecmp(line, "Content-Length")) {
			if (q->length >= 0 || parse_length(value, &q->length))
				return -1;
		} else if (!strcasecmp(line, "Transfer-Encoding")) {
			if (!strcasecmp(value, "chunked"))
				q->chunked = 1;
			else if (strcasecmp(value, "identity"))
				return -1;
		} else if (!strcasecmp(line, "Connection")) {
			if (strcasestr(value, "close"))
				q->close = 1;
		} else if (!strcasecmp(line, "Expect")) {
			q->expect = !strcasecmp(value, "100-continue");
		}
	}
	return q->chunked && q->length >= 0 ? -1 : 0;
}

/* size=<bytes> from the query, -1 when it is missing or not a number */
static long long query_size(char *query)
{
	char *save = NULL, *p;
	long long n;

	for (p = strtok_r(query, "&", &save); p; p = strtok_r(NULL, "&", &save))
		if (!strncmp(p, "size=", 5))
			return parse_length(p + 5, &n) ? -1 : n;
	return -1;
}

/* A new version of the app may ask for something else. Leave a trace of it. */
static void log_unknown(const struct request *q)
{
	char path[sizeof(q->path)];
	size_t i;

	if (atomic_fetch_add(&stats->unknown, 1) >= MAX_UNKNOWN)
		return;
	for (i = 0; q->path[i]; i++)
		path[i] = q->path[i] > ' ' && q->path[i] < 127 ? q->path[i] : '?';
	path[i] = 0;
	syslog(LOG_NOTICE, "no such path: %s %s", strcmp(q->method, "GET") ? "other" : "GET", path);
}

/* Answer one request. Returns 0 to keep the connection. */
static int serve_one(struct conn *c)
{
	struct request q;
	char *end;
	int get, bad;

	while (!(end = strstr(c->buf, "\r\n\r\n"))) {
		if (c->len >= HEAD_MAX) {
			reply(c->fd, "431 Request Header Fields Too Large", "text/plain", "", 1);
			return -1;
		}
		if (!fill(c))
			return -1;
	}
	*end = 0;
	bad = parse_head(c->buf, &q);
	consume(c, (size_t)(end - c->buf) + 4);
	if (bad) {
		reply(c->fd, "400 Bad Request", "text/plain", "", 1);
		return -1;
	}

	get = !strcmp(q.method, "GET");
	if (!strcmp(q.path, "/upload")) {
		if (strcmp(q.method, "POST")) {
			reply(c->fd, "405 Method Not Allowed", "text/plain", "", 1);
			return -1;
		}
		if (q.expect && send_all(c->fd, "HTTP/1.1 100 Continue\r\n\r\n", 25))
			return -1;
		atomic_fetch_add(&stats->tests, 1);
		if (!q.chunked && q.length < 0)
			q.close = 1;	/* the body ends when the client closes */
		if (q.chunked ? discard_chunked(c) : discard(c, q.length))
			return -1;
		return reply(c->fd, "200 OK", "text/plain", "OK", q.close) || q.close;
	}

	/* No other request has a use for a body. */
	if (q.chunked || q.length > 0)
		q.close = 1;

	if (!strcmp(q.path, "/hello") || !strcmp(q.path, "/ping") || !strcmp(q.path, "/download")) {
		if (!get) {
			reply(c->fd, "405 Method Not Allowed", "text/plain", "", 1);
			return -1;
		}
		if (q.path[1] == 'h')
			return reply(c->fd, "200 OK", "application/json",
				     "{\"version\":\"" VERSION "\"}", q.close) || q.close;
		if (q.path[1] == 'p')
			return reply(c->fd, "200 OK", "application/json",
				     "{\"pong\":true}", q.close) || q.close;

		long long size = query_size(q.query);

		if (size < 0) {
			reply(c->fd, "400 Bad Request", "text/plain", "", 1);
			return -1;
		}
		atomic_fetch_add(&stats->tests, 1);
		return send_download(c->fd, size) || q.close;
	}
	log_unknown(&q);
	return reply(c->fd, "404 Not Found", "text/plain", "", q.close) || q.close;
}

static void serve(int fd)
{
	static struct conn c;
	struct timeval t = { .tv_sec = IDLE_SECONDS };
	int one = 1;

	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof(t));
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	c.fd = fd;
	while (!serve_one(&c))
		;
	/* Let the last answer out before the socket goes away. */
	shutdown(fd, SHUT_WR);
	close(fd);
}

/* ---- server -------------------------------------------------------------- */

static int listen_on(const char *dev, const char *addr, int port)
{
	struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
	int one = 1, fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);

	if (fd < 0)
		die("socket: %s", strerror(errno));
	if (inet_pton(AF_INET, addr, &sa.sin_addr) != 1)
		die("not an IPv4 address: %s", addr);
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (dev && setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, dev, (socklen_t)strlen(dev) + 1))
		die("cannot use device %s: %s", dev, strerror(errno));
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) || listen(fd, 64))
		die("cannot listen on %s port %d: %s", dev ? dev : addr, port, strerror(errno));
	return fd;
}

static void make_data(void)
{
	uint64_t x = 0x9e3779b97f4a7c15ULL ^ (uint64_t)time(NULL);
	size_t i;

	data_fd = memfd_create("speedtest", MFD_CLOEXEC);
	if (data_fd >= 0 && ftruncate(data_fd, DATA_SIZE)) {
		close(data_fd);
		data_fd = -1;
	}
	data = mmap(NULL, DATA_SIZE, PROT_READ | PROT_WRITE,
		    data_fd >= 0 ? MAP_SHARED : MAP_PRIVATE | MAP_ANONYMOUS, data_fd, 0);
	if (data == MAP_FAILED)
		die("no memory for the test data");
	/* Random bytes, so that nothing on the way can compress them. */
	for (i = 0; i < DATA_SIZE; i += sizeof(x)) {
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		memcpy(data + i, &x, sizeof(x));
	}
}

static void drop_root(const char *user)
{
	struct passwd *pw;

	if (getuid())
		return;
	if (!(pw = getpwnam(user)))
		die("no such user: %s", user);
	if (setgroups(0, NULL) || setgid(pw->pw_gid) || setuid(pw->pw_uid))
		die("cannot become %s: %s", user, strerror(errno));
}

static void reap(void)
{
	pid_t pid;
	int i;

	while ((pid = waitpid(-1, NULL, WNOHANG)) > 0)
		for (i = 0; i < child_count; i++)
			if (children[i] == pid) {
				children[i] = children[--child_count];
				break;
			}
}

static uint64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static void write_status(int fd, uint64_t *last_ms, uint64_t *last_sent, uint64_t *last_recv)
{
	uint64_t ms = now_ms(), sent = atomic_load(&stats->sent), recvd = atomic_load(&stats->received);
	uint64_t dt = ms - *last_ms;
	char out[256];
	int n;

	if (fd < 0)
		return;
	if (!dt)
		dt = 1;
	n = snprintf(out, sizeof(out),
		     "{\"connections\":%d,\"transfers\":%llu,\"sent\":%llu,\"received\":%llu,"
		     "\"down_kbps\":%llu,\"up_kbps\":%llu}\n",
		     child_count, (unsigned long long)atomic_load(&stats->tests),
		     (unsigned long long)sent, (unsigned long long)recvd,
		     (unsigned long long)((sent - *last_sent) * 8 / dt),
		     (unsigned long long)((recvd - *last_recv) * 8 / dt));
	/* Pad with spaces: the file never gets shorter, so a reader never sees half a line. */
	if (n > 0 && n < (int)sizeof(out)) {
		memset(out + n - 1, ' ', sizeof(out) - (size_t)n + 1);
		out[sizeof(out) - 1] = '\n';
		if (pwrite(fd, out, sizeof(out), 0) < 0)
			syslog(LOG_DEBUG, "status file: %s", strerror(errno));
	}
	*last_ms = ms;
	*last_sent = sent;
	*last_recv = recvd;
}

static int number(const char *s, int min, int max, const char *what)
{
	char *end;
	long n = strtol(s, &end, 10);

	if (!*s || *end || n < min || n > max) {
		syslog(LOG_ERR, "%s must be a number from %d to %d", what, min, max);
		exit(2);
	}
	return (int)n;
}

static void usage(FILE *f)
{
	fprintf(f,
		"usage: wifiman-speedtest [-i device]... [-a address] [-p port] [-c connections]\n"
		"                         [-s status file] [-u user]\n"
		"  -i  only answer on this network device, for example br-lan (up to %d)\n"
		"  -a  listen address (0.0.0.0)\n"
		"  -p  port (%d, the only one the app uses)\n"
		"  -c  most connections at a time (32)\n"
		"  -s  write counters to this file while a test runs\n"
		"  -u  user to run as after start (nobody)\n"
		"  -V  print the version\n", MAX_LISTEN, DEFAULT_PORT);
}

int main(int argc, char **argv)
{
	const char *dev[MAX_LISTEN] = { NULL }, *addr = "0.0.0.0", *status = NULL, *user = "nobody";
	int devs = 0, port = DEFAULT_PORT, max = 32, status_fd = -1, i, opt, rounds = 0;
	uint64_t last_ms, last_sent = 0, last_recv = 0;
	struct pollfd pfd[MAX_LISTEN];
	struct sigaction sa = { .sa_handler = on_stop };
	sigset_t block, normal;

	openlog("wifiman-speedtest", LOG_PERROR | LOG_PID, LOG_DAEMON);
	while ((opt = getopt(argc, argv, "i:a:p:c:s:u:Vh")) != -1) {
		switch (opt) {
		case 'i':
			if (devs == MAX_LISTEN || !*optarg || strlen(optarg) >= IFNAMSIZ) {
				syslog(LOG_ERR, "bad or too many devices");
				return 2;
			}
			/* Two networks can share a device, which can only be used once. */
			for (i = 0; i < devs && strcmp(dev[i], optarg); i++)
				;
			if (i == devs)
				dev[devs++] = optarg;
			break;
		case 'a': addr = optarg; break;
		case 'p': port = number(optarg, 1, 65535, "port"); break;
		case 'c': max = number(optarg, 1, MAX_CLIENTS, "connections"); break;
		case 's': status = optarg; break;
		case 'u': user = optarg; break;
		case 'V': puts(VERSION); return 0;
		case 'h': usage(stdout); return 0;
		default: usage(stderr); return 2;
		}
	}
	if (optind != argc) {
		usage(stderr);
		return 2;
	}

	signal(SIGPIPE, SIG_IGN);
	stats = mmap(NULL, sizeof(*stats), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (stats == MAP_FAILED)
		die("no memory");
	make_data();
	for (i = 0; i < (devs ? devs : 1); i++) {
		pfd[i].fd = listen_on(dev[i], addr, port);
		pfd[i].events = POLLIN;
	}
	if (!devs)
		devs = 1;
	if (status && (status_fd = open(status, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644)) < 0)
		die("cannot write %s: %s", status, strerror(errno));
	drop_root(user);

	/* Signals only arrive inside ppoll(), so none is missed between checks. */
	sigemptyset(&block);
	sigaddset(&block, SIGTERM);
	sigaddset(&block, SIGINT);
	sigaddset(&block, SIGCHLD);
	sigprocmask(SIG_BLOCK, &block, &normal);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sa.sa_handler = on_child;
	sigaction(SIGCHLD, &sa, NULL);

	last_ms = now_ms();
	write_status(status_fd, &last_ms, &last_sent, &last_recv);
	syslog(LOG_INFO, "version %s ready on port %d", VERSION, port);
	while (!stopping) {
		struct timespec second = { .tv_sec = 1 };
		int n;

		reap();
		if (child_count)
			rounds = 2;
		if (rounds && now_ms() - last_ms >= 1000) {
			write_status(status_fd, &last_ms, &last_sent, &last_recv);
			rounds--;
		}
		/* Two rounds after the last connection, so that the speed ends at 0. */
		n = ppoll(pfd, (nfds_t)devs, rounds ? &second : NULL, &normal);
		if (n <= 0)
			continue;
		for (i = 0; i < devs; i++) {
			pid_t pid;
			int fd;

			if (!(pfd[i].revents & POLLIN))
				continue;
			fd = accept4(pfd[i].fd, NULL, NULL, SOCK_CLOEXEC);
			if (fd < 0)
				continue;
			reap();
			if (child_count >= max) {
				reply(fd, "503 Service Unavailable", "text/plain", "", 1);
				close(fd);
				continue;
			}
			if (!rounds)
				last_ms = now_ms();
			pid = fork();
			if (!pid) {
				signal(SIGTERM, SIG_DFL);
				signal(SIGINT, SIG_DFL);
				signal(SIGCHLD, SIG_DFL);
				prctl(PR_SET_PDEATHSIG, SIGTERM);
				sigprocmask(SIG_SETMASK, &normal, NULL);
				for (i = 0; i < devs; i++)
					close(pfd[i].fd);
				if (status_fd >= 0)
					close(status_fd);
				serve(fd);
				_exit(0);
			}
			if (pid > 0)
				children[child_count++] = pid;
			else
				syslog(LOG_WARNING, "fork: %s", strerror(errno));
			close(fd);
		}
	}
	for (i = 0; i < child_count; i++)
		kill(children[i], SIGTERM);
	return 0;
}
