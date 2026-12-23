#!/bin/sh
# Update test, run on an (emulated) OpenWrt router as root:
#   router-update-test.sh <older service package> <new service package>
# Checks that the new program runs after the update, without a restart by hand.
if command -v apk >/dev/null; then
	add() { apk add --allow-untrusted --force-non-repository "$1"; }
else
	add() { opkg install "$1"; }
fi
version() { wget -T 3 -qO- http://192.168.1.1:8901/hello; }
wait_for_answer() {
	n=0
	until version >/dev/null 2>&1; do
		n=$((n + 1))
		[ "$n" -lt 15 ] || return 1
		sleep 1
	done
}

add "$1" || exit 1
sleep 3
wait_for_answer
before=$(version)
add "$2" || exit 1
sleep 3
wait_for_answer
after=$(version)
got=$(wget -T 20 -qO- "http://192.168.1.1:8901/speedtest/lan/download?size=300000" | wc -c)
echo "before: $before  after: $after  download: $got of 300000 bytes"
if [ -n "$after" ] && [ "$before" != "$after" ] && [ "$got" = 300000 ]; then
	echo "ok"
else
	echo "FAILED"
	exit 1
fi
