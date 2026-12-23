# WiFiman speed test for OpenWrt

The Signal tab of the WiFiman app can show live throughput between the phone and the router. The app
only does that when the phone's default gateway answers on port 8901, which UniFi gateways do. These
two packages make an OpenWrt router answer too:

- `wifiman-speedtest`: the service
- `luci-app-wifiman-speedtest`: a page under **Services > WiFiman Speed Test** with status and settings

![The WiFiman Speed Test page in LuCI during a test](docs/luci-page.png)

The speed in the picture comes from an emulated router. It says nothing about real hardware.

## Install

The packages in `dist/` are for routers with the architecture `aarch64_cortex-a53`, such as the
GL-MT6000 (Flint 2) with plain OpenWrt. Copy the two files for your release to `/tmp` on the router.

OpenWrt 25.12:

```sh
apk add --allow-untrusted /tmp/wifiman-speedtest-1.0.1-r1.apk /tmp/luci-app-wifiman-speedtest-1.0.0-r1.apk
```

OpenWrt 24.10:

```sh
opkg install /tmp/wifiman-speedtest_1.0.1-r1_aarch64_cortex-a53.ipk /tmp/luci-app-wifiman-speedtest_1.0.0-r1_all.ipk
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

## Tested

| What | Where |
|---|---|
| Requests like the app's, wrong requests, many connections | On a computer, x86 build and ARM build in an emulator |
| Update from 1.0.0 to 1.0.1 | Emulated routers, OpenWrt 25.12.7 and 24.10.8 |
| Install, on and off, crash, network restart, LAN down and up, WAN blocked, removal, LuCI page | Emulated router, OpenWrt 25.12.7 |
| Install, LAN down and up, WAN blocked, LuCI page | Emulated router, OpenWrt 24.10.8 |
| Install, LuCI page, the Android app finds the router (1.0.0) | GL-MT6000 |
| Speed shown in the app with 1.0.1, start after a reboot, iPhone | **Not tested yet** |

## Build and test

```sh
tools/build.sh <OpenWrt SDK folder> <output folder>
python3 tests/test_server.py <binary>
```

`tests/router-test.sh` and `tests/router-update-test.sh` run on an emulated router, `tests/luci-page.js` opens the page in a browser, and
`tests/signal-tab` is a small client that sends what the Signal tab sends. What the app expects is in
`docs/PROTOCOL.md`.
