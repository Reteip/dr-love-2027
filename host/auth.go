package main

import (
	"crypto/hmac"
	"crypto/sha256"
	"crypto/subtle"
	_ "embed"
	"encoding/hex"
	"html/template"
	"net"
	"net/http"
	"strconv"
	"strings"
	"sync"
	"time"
)

//go:embed login.html
var loginHTML string

var loginPage = template.Must(template.New("login").Parse(loginHTML))

const (
	cookieName   = "drlove_session"
	sessionTTL   = 30 * 24 * time.Hour
	maxFailures  = 10
	failureReset = 15 * time.Minute
)

type auth struct {
	password []byte
	secret   []byte

	mu       sync.Mutex
	failures map[string]*failure
}

type failure struct {
	n     int
	first time.Time
}

// Without an explicit secret the session key follows the password: changing it logs everybody out.
func newAuth(password, secret string) *auth {
	if secret == "" {
		sum := sha256.Sum256([]byte("drlove-session|" + password))
		secret = hex.EncodeToString(sum[:])
	}
	return &auth{password: []byte(password), secret: []byte(secret), failures: map[string]*failure{}}
}

func (a *auth) sign(exp int64) string {
	m := hmac.New(sha256.New, a.secret)
	m.Write([]byte("drlove|" + strconv.FormatInt(exp, 10)))
	return strconv.FormatInt(exp, 10) + "." + hex.EncodeToString(m.Sum(nil))
}

func (a *auth) valid(r *http.Request, now time.Time) bool {
	c, err := r.Cookie(cookieName)
	if err != nil {
		return false
	}
	expStr, _, ok := strings.Cut(c.Value, ".")
	exp, err := strconv.ParseInt(expStr, 10, 64)
	if !ok || err != nil || now.Unix() > exp {
		return false
	}
	return hmac.Equal([]byte(c.Value), []byte(a.sign(exp)))
}

// clientIP: behind Cloudflare the visitor's address is in CF-Connecting-IP.
func clientIP(r *http.Request) string {
	if ip := r.Header.Get("CF-Connecting-IP"); ip != "" {
		return ip
	}
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		return r.RemoteAddr
	}
	return host
}

func (a *auth) blocked(ip string, now time.Time) bool {
	a.mu.Lock()
	defer a.mu.Unlock()
	f := a.failures[ip]
	if f != nil && now.Sub(f.first) > failureReset {
		delete(a.failures, ip)
		return false
	}
	return f != nil && f.n >= maxFailures
}

func (a *auth) fail(ip string, now time.Time) {
	a.mu.Lock()
	defer a.mu.Unlock()
	for k, f := range a.failures { // keep the map small
		if now.Sub(f.first) > failureReset {
			delete(a.failures, k)
		}
	}
	f := a.failures[ip]
	if f == nil {
		f = &failure{first: now}
		a.failures[ip] = f
	}
	f.n++
}

func safeNext(next string) string {
	if !strings.HasPrefix(next, "/") || strings.HasPrefix(next, "//") || strings.Contains(next, "\\") {
		return "/"
	}
	return next
}

func secureRequest(r *http.Request) bool {
	return r.TLS != nil || r.Header.Get("X-Forwarded-Proto") == "https"
}

func (a *auth) handleLogin(w http.ResponseWriter, r *http.Request) {
	next := safeNext(r.FormValue("next"))
	data := struct{ Next, Error string }{Next: next}
	if r.Method == http.MethodPost {
		now := time.Now()
		ip := clientIP(r)
		switch {
		case a.blocked(ip, now):
			w.WriteHeader(http.StatusTooManyRequests)
			data.Error = "Te vaak een verkeerd wachtwoord. Probeer het later opnieuw."
		case subtle.ConstantTimeCompare([]byte(r.FormValue("password")), a.password) == 1:
			exp := now.Add(sessionTTL)
			http.SetCookie(w, &http.Cookie{
				Name: cookieName, Value: a.sign(exp.Unix()), Path: "/", Expires: exp,
				HttpOnly: true, Secure: secureRequest(r), SameSite: http.SameSiteLaxMode,
			})
			http.Redirect(w, r, next, http.StatusSeeOther)
			return
		default:
			a.fail(ip, now)
			time.Sleep(400 * time.Millisecond)
			w.WriteHeader(http.StatusUnauthorized)
			data.Error = "Onjuist wachtwoord."
		}
	}
	w.Header().Set("Content-Type", "text/html; charset=utf-8")
	loginPage.Execute(w, data)
}

func (a *auth) handleLogout(w http.ResponseWriter, r *http.Request) {
	http.SetCookie(w, &http.Cookie{Name: cookieName, Value: "", Path: "/", MaxAge: -1, HttpOnly: true})
	http.Redirect(w, r, "/login", http.StatusSeeOther)
}

// require lets logged-in visitors through; pages redirect to /login, everything else gets 401.
func (a *auth) require(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if a.valid(r, time.Now()) {
			next.ServeHTTP(w, r)
			return
		}
		if r.Method == http.MethodGet && r.Header.Get("Upgrade") == "" {
			http.Redirect(w, r, "/login?next="+template.URLQueryEscaper(r.URL.RequestURI()), http.StatusSeeOther)
			return
		}
		http.Error(w, "niet ingelogd", http.StatusUnauthorized)
	})
}
