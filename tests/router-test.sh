#!/bin/sh
# Install test, run on an (emulated) OpenWrt 25.12 router as root:
#   router-test.sh <service.apk> <luci.apk>
# It needs ip-full and kmod-veth for a LAN client of its own. It removes the
# packages at the end, so do not run it on a router in use.
fails=0
check() {	# <what> <command...>
	what=$1; shift
	if "$@" >/tmp/check.out 2>&1; then echo "ok      $what"; else echo "FAILED  $what"; sed 's/^/        /' /tmp/check.out; fails=$((fails + 1)); fi
}
pid() { pgrep -o -f '^/usr/sbin/wifiman-speedtest'; }
on_br_lan() { [ "$(tr '\0' '\n' <"/proc/$(pid)/cmdline" | grep -A1 -x -e -i | tr '\n' ' ')" = "-i br-lan " ]; }
until_ok() { n=0; until "$@" >/dev/null 2>&1; do n=$((n + 1)); [ "$n" -lt 15 ] || return 1; sleep 1; done; }
lan() { ip netns exec lanc "$@"; }
hello() { lan wget -T 3 -qO- http://192.168.1.1:8901/hello | grep -q '"version":"1'; }
lan_up() { ubus call network.interface.lan status | grep -q '"up": true'; }
no_hello() { ! hello; }
listening() { netstat -ltn | grep -q ":8901 "; }
not_listening() { ! listening; }
bytes() { [ "$(lan wget -T 20 -qO- "http://192.168.1.1:8901/speedtest/lan/download?size=$1" | wc -c)" = "$1" ]; }
wan_refused() { ! wget -T 3 -qO- "http://$(ip -4 -o addr show eth1 | sed 's/.*inet \([0-9.]*\).*/\1/'):8901/hello"; }
as_nobody() { grep -q '^Uid:.65534' "/proc/$(pid)/status"; }
status_file() { jsonfilter -i /tmp/run/wifiman-speedtest.json -e '@.sent' | grep -qx "$1"; }
file_read() { ubus call file read "{\"ubus_rpc_session\":\"$sid\",\"path\":\"/tmp/run/wifiman-speedtest.json\"}" | grep -q connections; }

# netifd rebuilds br-lan on a restart, which drops the client's port from it.
plug() {
	until_ok ip link show br-lan
	ip link set lanc0 master br-lan up
}

if ! ip netns list | grep -q lanc; then
	ip netns add lanc
	ip link add lanc0 type veth peer name lanc1
	ip link set lanc1 netns lanc
	ip -n lanc addr add 192.168.1.77/24 dev lanc1
	ip -n lanc link set lanc1 up
	ip -n lanc route add default via 192.168.1.1
fi
plug

# An image that runs from RAM asks for --force-non-repository.
check "install" apk add --allow-untrusted --force-non-repository "$1" "$2"
[ $fails = 0 ] || exit 1
check "starts by itself and answers a LAN client" until_ok hello
check "download of 20 MB has the right size" bytes 20000000
check "counters" until_ok status_file 20000000
check "runs as nobody" as_nobody
check "listens on br-lan only" on_br_lan
check "does not answer on the WAN address" wan_refused

old=$(pid)
kill -9 "$old"
check "comes back after a crash" until_ok hello

reload_config	# only notices changes made after its previous run
uci set wifiman-speedtest.main.enabled=0; uci commit wifiman-speedtest; reload_config
check "off in the settings stops it" until_ok not_listening
check "and it no longer answers" no_hello
uci set wifiman-speedtest.main.enabled=1; uci commit wifiman-speedtest; reload_config
check "on in the settings starts it" until_ok hello

index=$(cat /sys/class/net/br-lan/ifindex)
/etc/init.d/network restart
sleep 3; until_ok lan_up; plug
echo "        br-lan was device $index, is now $(cat /sys/class/net/br-lan/ifindex)"
check "answers again after a network restart" until_ok hello
ifdown lan; sleep 2; ifup lan
until_ok lan_up; plug
echo "        br-lan is now $(cat /sys/class/net/br-lan/ifindex)"
check "answers again after the LAN went down and up" until_ok hello

/etc/init.d/wifiman-speedtest stop
ifdown lan; sleep 2
/etc/init.d/wifiman-speedtest start
check "waits while the LAN is down, as early at boot" until_ok not_listening
ifup lan
until_ok lan_up; plug
check "starts when the LAN comes up" until_ok hello

uci set network.lan2=interface; uci set network.lan2.device=br-lan; uci set network.lan2.proto=static
uci set network.lan2.ipaddr=192.168.77.1; uci set network.lan2.netmask=255.255.255.0; uci commit network
/etc/init.d/network reload; sleep 3
uci add_list wifiman-speedtest.main.interface=lan2; uci commit wifiman-speedtest
/etc/init.d/wifiman-speedtest restart; sleep 2; plug
check "two networks on one device" until_ok hello

/etc/init.d/wifiman-speedtest stop
check "stop" until_ok not_listening
/etc/init.d/wifiman-speedtest start
check "start" until_ok hello
check "enabled at boot" /etc/init.d/wifiman-speedtest enabled

# What the LuCI page needs, with the rights of a LuCI login (no root password here).
sid=$(ubus call session login '{"username":"root","password":""}' | jsonfilter -e '@.ubus_rpc_session')
check "status file can be read over rpcd" file_read
check "menu entry" jsonfilter -i /usr/share/luci/menu.d/luci-app-wifiman-speedtest.json -e '@["admin/services/wifiman-speedtest"].title'
check "page is served" sh -c 'wget -qO- http://192.168.1.1/luci-static/resources/view/wifiman-speedtest.js | grep -q "WiFiman Speed Test"'

check "remove" apk del luci-app-wifiman-speedtest wifiman-speedtest
check "stopped after removal" until_ok not_listening
check "no files left but the settings" sh -c '! find /usr/sbin /etc/init.d /etc/rc.d /usr/share /www -name "*wifiman*" | grep .'

[ $fails = 0 ] && echo "all passed" || echo "$fails failed"
exit $fails
