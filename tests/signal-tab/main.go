// Make the requests WiFiman's Signal tab makes, with the same HTTP library
// (Go's) and the same headers: detection within 500 ms, then several endless
// downloads. An upload follows, which the app's normal speed test uses.
//
//	go run ./tests/signal-tab -host 192.168.1.1
//
// This is a stand-in written from docs/PROTOCOL.md, not the app.
package main

import (
	"bytes"
	"context"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"net/http"
	"os"
	"sync"
	"sync/atomic"
	"time"
)

func fail(format string, a ...any) {
	fmt.Printf("FAILED: "+format+"\n", a...)
	os.Exit(1)
}

func getJSON(c *http.Client, url string, into any) time.Duration {
	start := time.Now()
	r, err := c.Get(url)
	if err != nil {
		fail("%v", err)
	}
	defer r.Body.Close()
	if r.StatusCode != 200 {
		fail("%s: %s", url, r.Status)
	}
	if err := json.NewDecoder(r.Body).Decode(into); err != nil {
		fail("%s: %v", url, err)
	}
	return time.Since(start)
}

func main() {
	host := flag.String("host", "127.0.0.1", "address of the router")
	port := flag.Int("port", 8901, "port")
	streams := flag.Int("streams", 6, "connections at a time")
	seconds := flag.Int("seconds", 5, "length of each direction")
	flag.Parse()
	base := fmt.Sprintf("http://%s:%d", *host, *port)

	var hello struct {
		Version *string `json:"version"`
	}
	if d := getJSON(&http.Client{Timeout: 500 * time.Millisecond}, base+"/hello", &hello); hello.Version == nil {
		fail("/hello has no version")
	} else {
		fmt.Printf("detected: version %s in %v\n", *hello.Version, d.Round(time.Millisecond))
	}
	var ping struct {
		Pong bool `json:"pong"`
	}
	base += "/speedtest/lan" // only the detection goes without it
	c := &http.Client{Transport: &http.Transport{MaxIdleConnsPerHost: *streams}}
	if d := getJSON(c, base+"/ping", &ping); !ping.Pong {
		fail("/ping has no pong")
	} else {
		fmt.Printf("ping: %v\n", d.Round(time.Microsecond))
	}

	for _, upload := range []bool{false, true} {
		ctx, cancel := context.WithTimeout(context.Background(), time.Duration(*seconds)*time.Second)
		var total, errors, done atomic.Int64
		var wg sync.WaitGroup
		for i := 0; i < *streams; i++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				// Start small and grow, as the app does to fit the link.
				for size := int64(512 * 1024); ctx.Err() == nil; size = min(size*2, 64<<20) {
					var req *http.Request
					if upload {
						req, _ = http.NewRequestWithContext(ctx, "POST", base+"/upload", bytes.NewReader(make([]byte, size)))
						req.TransferEncoding = []string{"identity"}
						req.Header.Set("Content-Type", "application/octet-stream")
					} else {
						req, _ = http.NewRequestWithContext(ctx, "GET", fmt.Sprintf("%s/download?size=%d", base, size), nil)
						req.Header.Set("Accept-Encoding", "identity")
					}
					r, err := c.Do(req)
					if err != nil {
						if ctx.Err() == nil {
							errors.Add(1)
							fmt.Println(err)
						}
						return
					}
					n, err := io.Copy(io.Discard, r.Body)
					r.Body.Close()
					if ctx.Err() == nil && (err != nil || r.StatusCode != 200 || (!upload && n != size)) {
						errors.Add(1)
						fmt.Println(r.Status, n, err)
						return
					}
					if upload {
						n = size
					}
					total.Add(n)
					done.Add(1)
				}
			}()
		}
		wg.Wait()
		cancel()
		name := "download"
		if upload {
			name = "upload"
		}
		fmt.Printf("%s: %d transfers, %.0f Mbit/s\n", name, done.Load(), float64(total.Load())*8/1e6/float64(*seconds))
		if errors.Load() > 0 || done.Load() == 0 {
			fail("%s: %d errors", name, errors.Load())
		}
	}
}
