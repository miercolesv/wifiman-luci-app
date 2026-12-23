#!/bin/sh
# Shows why the Latency tab of the app can be red on OpenWrt, on an emulated
# router as root. It changes the DNS settings, so do not run it on a router in use.
#
# The app looks up wmA<number>.wifiman.ubncloud.com, which always answers
# 192.0.2.0. dnsmasq's rebind protection, on by default, drops that answer.
set -e
up=127.0.0.1#5355
lookup() { nslookup -type=a "$1.wifiman.ubncloud.com" 127.0.0.1 2>/dev/null | grep -q '192\.0\.2\.0'; }
restart() { uci commit dhcp; /etc/init.d/dnsmasq restart 2>/dev/null; sleep 8; }

# Stands in for the DNS on the internet, with the answer the real one gives.
dnsmasq --no-daemon --no-resolv --no-hosts --conf-file=/dev/null -p 5355 --listen-address=127.0.0.1 \
	--bind-interfaces --address=/wifiman.ubncloud.com/192.0.2.0 >/dev/null 2>&1 &
trap 'kill $!' EXIT
uci set dhcp.@dnsmasq[0].noresolv=1
uci add_list dhcp.@dnsmasq[0].server="$up"
restart
if lookup wmA1; then echo "FAILED  blocked with the default settings"; exit 1; fi
logread | grep -q 'rebind attack detected: wmA1\.wifiman' || { echo "FAILED  blocked for another reason"; exit 1; }
echo "ok      blocked with the default settings"
uci add_list dhcp.@dnsmasq[0].rebind_domain='wifiman.ubncloud.com'
restart
lookup wmA2 || { echo "FAILED  answered after the exception"; exit 1; }
echo "ok      answered after the exception"
