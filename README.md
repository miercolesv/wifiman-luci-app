# WiFiman speed test for OpenWrt

The Signal tab of the WiFiman app can show live throughput between the phone and the router. The app
only does that when the phone's default gateway answers on port 8901, which UniFi gateways do. These
two packages make an OpenWrt router answer too:

- `wifiman-speedtest`: the service
- `luci-app-wifiman-speedtest`: a page under **Services > WiFiman Speed Test** with status and settings

<img src="docs/signal-tab.png" width="300" alt="The Signal tab of WiFiman with live throughput to the router">

An Android phone on Wi-Fi with a GL-MT6000 (Flint 2) that runs OpenWrt.

![The WiFiman Speed Test page in LuCI during a test](docs/luci-page.png)

The page in LuCI. The speed in this second picture comes from an emulated router and says nothing about
real hardware.

This is not made or endorsed by Ubiquiti. WiFiman and UniFi are trademarks of Ubiquiti Inc.

## Install

Download the two packages for your OpenWrt version from **Releases** and copy them to `/tmp` on the router
(`scp -O <files> root@192.168.1.1:/tmp/`). They are for the architecture `aarch64_cortex-a53`, such as the
GL-MT6000 (Flint 2) with plain OpenWrt. `cat /etc/apk/arch` or `opkg print-architecture` shows yours.
For another router see [Build and test](#build-and-test).

OpenWrt 25.12:

```sh
apk add --allow-untrusted /tmp/wifiman-speedtest-1.0.2-r1.apk /tmp/luci-app-wifiman-speedtest-1.1.0-r1.apk
```

OpenWrt 24.10:

```sh
opkg install /tmp/wifiman-speedtest_1.0.2-r1_aarch64_cortex-a53.ipk /tmp/luci-app-wifiman-speedtest_1.1.0-r1_all.ipk
```

The service starts by itself. Connect the phone to the router's network and open the Signal tab. Log in
to LuCI again if the page is not in the menu.

To update, install the newer package the same way. The service restarts by itself.

Remove it with `apk del luci-app-wifiman-speedtest wifiman-speedtest`, or `opkg remove` and the same names.

## Good to know

- It only answers on the networks chosen in the settings (`lan` at first), never on the WAN. There is no
  login, because the app has none for local servers.
- It works through access points, as long as the router is the phone's default gateway. The figure is then
  for the whole way from the phone to the router.
- While the tab is open the test uses as much Wi-Fi capacity as it can get.
- Settings are in `/etc/config/wifiman-speedtest`. After a change over SSH run
  `/etc/init.d/wifiman-speedtest reload`.
- If the app finds the router but shows no speed, look at `logread -e wifiman-speedtest`. A line with
  `no such path` means the app asked for something this version does not know.
- Nothing is written to flash while it runs.

### The Latency tab is red

If the tab shows good times and `DNS Latency: N/A` on a red background, the app's DNS check gets no answer.
This is separate from the speed test. The app looks up a name under `wifiman.ubncloud.com` that answers with
the reserved address 192.0.2.0, and OpenWrt's DNS rebind protection, on by default, drops such answers.
`logread | grep -i rebind` then lists the name.

To allow it, turn on **Allow the DNS check of the app** under **Services > WiFiman Speed Test**. The
protection stays on for all other names. The switch is off at first. It changes the DHCP and DNS settings of
the router, so turn it off before you remove the package if you do not want to keep the exception.

The same over SSH:

```sh
uci add_list dhcp.@dnsmasq[0].rebind_domain='wifiman.ubncloud.com'
uci commit dhcp
service dnsmasq restart
```

## Tested

| What | Where |
|---|---|
| The Android app shows live speed in the Signal tab (1.0.1) | GL-MT6000 with OpenWrt |
| Requests like the app's, wrong and damaged requests, many connections | On a computer, x86 build and ARM build in an emulator |
| Update from 1.0.1 to 1.0.2 | Emulated routers, OpenWrt 25.12.7 and 24.10.8 |
| Install, on and off, crash, network restart, LAN down and up, two networks on one device, WAN blocked, removal, LuCI page | Emulated router, OpenWrt 25.12.7 |
| Install, LAN down and up, WAN blocked, LuCI page | Emulated router, OpenWrt 24.10.8 |
| The red Latency tab turns normal after the DNS exception | GL-MT6000 with OpenWrt and the Android app, emulated router with OpenWrt 25.12.7 |
| The DNS switch on the LuCI page, on and off, other exceptions kept | Emulated routers, OpenWrt 25.12.7 and 24.10.8 |
| Start after a reboot, the app on an iPhone, other routers | **Not tested yet** |

## Build and test

```sh
tools/build.sh <OpenWrt SDK folder> <output folder>
python3 tests/test_server.py <binary>
python3 tests/fuzz.py <binary>
```

The SDK must be the one for your router's target and OpenWrt version.

`tests/router-test.sh`, `tests/router-update-test.sh` and `tests/dns-rebind-test.sh` run on an emulated router, `tests/luci-page.js`
opens the page in a browser, and `tests/signal-tab` is a small client that sends what the Signal tab sends.
What the app expects is in `docs/PROTOCOL.md`.
