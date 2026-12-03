// Dr Love launcher: serves the embedded simulator and firmware installer on localhost and opens the browser.
// Web Serial (flashing) and the simulator both work offline because everything is embedded.
package main

import (
	"embed"
	"errors"
	"flag"
	"fmt"
	"io/fs"
	"net"
	"net/http"
	"os"
	"os/exec"
	"os/signal"
	"path"
	"runtime"
	"strings"
	"time"
)

//go:embed all:web
var bundle embed.FS

// A fixed port keeps the browser origin stable, so the simulator remembers the WLED address.
const defaultPort = 8027

// Explicit types: on Windows the registry can map .js to text/plain, which breaks ES modules.
var mimeTypes = map[string]string{
	".html": "text/html; charset=utf-8",
	".js":   "text/javascript; charset=utf-8",
	".json": "application/json",
	".css":  "text/css; charset=utf-8",
	".bin":  "application/octet-stream",
	".txt":  "text/plain; charset=utf-8",
}

func main() {
	port := flag.Int("port", defaultPort, "poort op 127.0.0.1")
	noBrowser := flag.Bool("no-browser", false, "browser niet automatisch openen")
	flag.Parse()

	web, err := fs.Sub(bundle, "web")
	if err != nil {
		fail(err)
	}
	version, _ := fs.ReadFile(web, "version.txt")
	ver := strings.TrimSpace(string(version))

	addr := fmt.Sprintf("127.0.0.1:%d", *port)
	ln, err := net.Listen("tcp", addr)
	if err != nil {
		// Another Dr Love window already serves this port: just open it.
		if alreadyRunning(addr) {
			fmt.Println("Dr Love draait al op http://" + addr + "/")
			if !*noBrowser {
				openBrowser("http://" + addr + "/")
			}
			return
		}
		if ln, err = net.Listen("tcp", "127.0.0.1:0"); err != nil {
			fail(err)
		}
	}
	url := "http://" + ln.Addr().String() + "/"

	files := http.FileServer(http.FS(web))
	handler := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if t, ok := mimeTypes[path.Ext(r.URL.Path)]; ok {
			w.Header().Set("Content-Type", t)
		}
		w.Header().Set("Cache-Control", "no-cache")
		w.Header().Set("X-Dr-Love", ver)
		files.ServeHTTP(w, r)
	})

	fmt.Printf("♥ Dr Love 2027 (%s)\n\n", ver)
	fmt.Println("  Simulator:        " + url + "viewer/")
	fmt.Println("  Firmware flashen: " + url + "flash/   (Chrome of Edge)")
	fmt.Println("\nLaat dit venster open zolang je de simulator gebruikt; sluit het (of Ctrl+C) om te stoppen.")

	go func() {
		srv := &http.Server{Handler: handler, ReadHeaderTimeout: 10 * time.Second}
		if err := srv.Serve(ln); err != nil && !errors.Is(err, http.ErrServerClosed) {
			fail(err)
		}
	}()
	if !*noBrowser {
		openBrowser(url)
	}
	stop := make(chan os.Signal, 1)
	signal.Notify(stop, os.Interrupt)
	<-stop
}

func alreadyRunning(addr string) bool {
	c := http.Client{Timeout: time.Second}
	resp, err := c.Get("http://" + addr + "/version.txt")
	if err != nil {
		return false
	}
	resp.Body.Close()
	return resp.Header.Get("X-Dr-Love") != ""
}

func openBrowser(url string) {
	var cmd *exec.Cmd
	switch runtime.GOOS {
	case "darwin":
		cmd = exec.Command("open", url)
	case "windows":
		cmd = exec.Command("rundll32", "url.dll,FileProtocolHandler", url)
	default:
		cmd = exec.Command("xdg-open", url)
	}
	if err := cmd.Start(); err != nil {
		fmt.Println("Open zelf je browser op " + url)
	}
}

func fail(err error) {
	fmt.Fprintln(os.Stderr, "fout:", err)
	if runtime.GOOS == "windows" {
		fmt.Println("Druk op Enter om te sluiten.")
		fmt.Scanln()
	}
	os.Exit(1)
}
