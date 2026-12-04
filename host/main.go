// Dr Love host: puts the simulator online, connected to the real costume.
//
// Visitors log in with one shared password, see the LED colours (no camera) and press the AED controls.
// Only the AED commands and the Beheer panel reach WLED (no settings, no updates), rate limited, through one
// shared connection to the ESP. Saving presets and the button mapping are separate POSTs with a backup first. Runs in Docker next to cloudflared; see host/README.md.
package main

import (
	"context"
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"net/url"
	"os"
	"os/signal"
	"path"
	"path/filepath"
	"strconv"
	"syscall"
	"time"
)

var mimeTypes = map[string]string{
	".html": "text/html; charset=utf-8",
	".js":   "text/javascript; charset=utf-8",
	".json": "application/json",
	".css":  "text/css; charset=utf-8",
	".svg":  "image/svg+xml",
	".txt":  "text/plain; charset=utf-8",
}

func env(key, def string) string {
	if v := os.Getenv(key); v != "" {
		return v
	}
	return def
}

func envFloat(key string, def float64) float64 {
	if f, err := strconv.ParseFloat(os.Getenv(key), 64); err == nil {
		return f
	}
	return def
}

func main() {
	listen := flag.String("listen", env("LISTEN", ":8080"), "luisteradres (LISTEN)")
	web := flag.String("web", env("WEB_DIR", "web"), "map met viewer/ en scenes/ (WEB_DIR); voor ontwikkelen: ../sim")
	wled := flag.String("wled", env("WLED_HOST", "drlove.local"), "IP of hostnaam van WLED (WLED_HOST)")
	scene := flag.String("scene", env("SCENE", "Defribilator_Proto"), "scene in scenes/ (SCENE)")
	password := flag.String("password", os.Getenv("DRLOVE_PASSWORD"), "wachtwoord voor bezoekers (DRLOVE_PASSWORD)")
	backups := flag.String("backups", env("BACKUP_DIR", "backups"), "map voor backups van presets en config vóór elke wijziging (BACKUP_DIR)")
	health := flag.Bool("healthcheck", false, "controleer een draaiende server (voor Docker HEALTHCHECK)")
	flag.Parse()

	if *health {
		os.Exit(healthcheck(*listen))
	}
	if len(*password) < 8 {
		log.Fatal("stel DRLOVE_PASSWORD in (minimaal 8 tekens)")
	}
	if _, err := os.Stat(filepath.Join(*web, "viewer", "index.html")); err != nil {
		log.Fatalf("geen simulator in %s: %v", *web, err)
	}

	h := newHub(hubConfig{
		wledHost:   *wled,
		maxClients: int(envFloat("MAX_VISITORS", 100)),
		rate:       envFloat("RATE_PER_SEC", 6),
		burst:      envFloat("RATE_BURST", 12),
		globalRate: envFloat("GLOBAL_RATE_PER_SEC", 25),
		maxHold:    time.Duration(envFloat("MAX_HOLD_SEC", 8) * float64(time.Second)),
		backupDir:  *backups,
	})
	a := newAuth(*password, os.Getenv("SESSION_SECRET"))

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	go h.run(ctx)

	srv := &http.Server{Addr: *listen, Handler: routes(a, h, *web, *scene), ReadHeaderTimeout: 10 * time.Second}
	go func() {
		<-ctx.Done()
		sctx, c := context.WithTimeout(context.Background(), 5*time.Second)
		defer c()
		srv.Shutdown(sctx)
	}()
	log.Printf("♥ Dr Love host op %s, WLED %s, scene %s", *listen, *wled, *scene)
	if err := srv.ListenAndServe(); err != http.ErrServerClosed {
		log.Fatal(err)
	}
}

func routes(a *auth, h *hub, webDir, scene string) http.Handler {
	files := http.FileServer(http.Dir(webDir))
	static := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		p := path.Clean(r.URL.Path)
		if r.URL.Path == "/" || p == "/index.html" {
			http.Redirect(w, r, "/viewer/?scene="+url.QueryEscape("../scenes/"+scene)+"&wled=self", http.StatusFound)
			return
		}
		// no directory listings
		if fi, err := os.Stat(filepath.Join(webDir, filepath.FromSlash(p))); err == nil && fi.IsDir() {
			if _, err := os.Stat(filepath.Join(webDir, filepath.FromSlash(p), "index.html")); err != nil {
				http.NotFound(w, r)
				return
			}
		}
		if t, ok := mimeTypes[path.Ext(p)]; ok {
			w.Header().Set("Content-Type", t)
		}
		w.Header().Set("Cache-Control", "no-cache")
		files.ServeHTTP(w, r)
	})

	mux := http.NewServeMux()
	mux.HandleFunc("/login", a.handleLogin)
	mux.HandleFunc("/logout", a.handleLogout)
	mux.HandleFunc("/healthz", func(w http.ResponseWriter, r *http.Request) {
		fmt.Fprintf(w, "ok wled=%t\n", h.online())
	})
	mux.Handle("/ws", a.require(http.HandlerFunc(h.serveWS)))
	mux.Handle("/drlove/live", a.require(http.HandlerFunc(h.serveLive)))
	mux.Handle("/drlove/meta", a.require(http.HandlerFunc(h.serveMeta)))
	mux.Handle("/drlove/palx", a.require(http.HandlerFunc(h.servePalx)))
	mux.Handle("/drlove/preset", a.require(h.adminPost(h.handlePreset)))
	mux.Handle("/drlove/map", a.require(h.adminPost(h.handleMap)))
	mux.Handle("/drlove/pulse", a.require(h.adminPost(h.handlePulse)))
	mux.Handle("/drlove/backups", a.require(http.HandlerFunc(h.serveBackups)))
	mux.Handle("/drlove/backups/", a.require(http.HandlerFunc(h.serveBackups)))
	mux.Handle("/", a.require(static))

	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("X-Content-Type-Options", "nosniff")
		w.Header().Set("X-Frame-Options", "DENY")
		w.Header().Set("Referrer-Policy", "same-origin")
		mux.ServeHTTP(w, r)
	})
}

func healthcheck(listen string) int {
	_, port, err := net.SplitHostPort(listen)
	if err != nil {
		port = "8080"
	}
	c := http.Client{Timeout: 3 * time.Second}
	resp, err := c.Get("http://127.0.0.1:" + port + "/healthz")
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		return 1
	}
	resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return 1
	}
	return 0
}
