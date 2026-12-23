# Local server protocol of the WiFiman app

Read from the code of the Android app 2.15.0. The iPhone app was not looked at.

- The Signal tab uses the phone's IPv4 default gateway if it answers `GET /hello` on TCP port 8901
  within 500 ms. Three Ubiquiti gateway models are refused. An unknown product is accepted.
- Plain HTTP, no login for a local server. `/hello` is asked for at the root. The app puts
  `/speedtest/lan` before the other paths, for example `/speedtest/lan/download?size=1000000`:

| Request | Answer |
|---|---|
| `GET /hello` | JSON `{"version":"<text>"}` |
| `GET /ping` | JSON `{"pong":true}` |
| `GET /download?size=<bytes>` | that many bytes, `application/octet-stream`, not cached or compressed |
| `POST /upload` | 200. The body is thrown away, raw or multipart |

- The continuous test only downloads. It repeats `/download` over several connections until the tab
  closes. `/ping` and `/upload` belong to the normal speed test.

`tools/app-functions.py` and `tools/app-types.py` were used to read the app's library. The app itself is
not part of this repository.
