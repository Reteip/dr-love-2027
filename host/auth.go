package main

import (
	"context"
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

type role int

const (
	roleNone role = iota
	roleVisitor
	roleAdmin // may also pick presets, brightness, effect, palette and colour
)

type roleKey struct{}

// roleOf returns the role that require() stored in the request context.
func roleOf(r *http.Request) role {
	ro, _ := r.Context().Value(roleKey{}).(role)
	return ro
}

type auth struct {
	password []byte
	admin    []byte // empty: no admin login
	adminTag string // part of signed admin cookies, so changing the admin password ends admin sessions
	secret   []byte

	mu       sync.Mutex
	failures map[string]*failure
}

type failure struct {
	n     int
	first time.Time
}

// Without an explicit secret the session key follows the passwords: changing one logs everybody out.
func newAuth(password, admin, secret string) *auth {
	if secret == "" {
		seed := "drlove-session|" + password
		if admin != "" {
			seed += "|admin|" + admin
		}
		sum := sha256.Sum256([]byte(seed))
		secret = hex.EncodeToString(sum[:])
	}
	tag := sha256.Sum256([]byte("drlove-admin|" + admin))
	return &auth{password: []byte(password), admin: []byte(admin), adminTag: hex.EncodeToString(tag[:8]),
		secret: []byte(secret), failures: map[string]*failure{}}
}

// Visitor cookies are "exp.sig", admin cookies "admin.exp.sig"; the role is part of the signed text.
func (a *auth) sign(ro role, exp int64) string {
	e := strconv.FormatInt(exp, 10)
	text, prefix := "drlove|"+e, ""
	if ro == roleAdmin {
		text, prefix = "drlove|admin|"+a.adminTag+"|"+e, "admin."
	}
	m := hmac.New(sha256.New, a.secret)
	m.Write([]byte(text))
	return prefix + e + "." + hex.EncodeToString(m.Sum(nil))
}

func (a *auth) role(r *http.Request, now time.Time) role {
	c, err := r.Cookie(cookieName)
	if err != nil {
		return roleNone
	}
	ro, v := roleVisitor, c.Value
	if rest, ok := strings.CutPrefix(v, "admin."); ok {
		if len(a.admin) == 0 {
			return roleNone
		}
		ro, v = roleAdmin, rest
	}
	expStr, _, ok := strings.Cut(v, ".")
	exp, err := strconv.ParseInt(expStr, 10, 64)
	if !ok || err != nil || now.Unix() > exp || !hmac.Equal([]byte(c.Value), []byte(a.sign(ro, exp))) {
		return roleNone
	}
	return ro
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
		ro := a.check(r.FormValue("password"))
		switch {
		case a.blocked(ip, now):
			w.WriteHeader(http.StatusTooManyRequests)
			data.Error = "Te vaak een verkeerd wachtwoord. Probeer het later opnieuw."
		case ro != roleNone:
			exp := now.Add(sessionTTL)
			http.SetCookie(w, &http.Cookie{
				Name: cookieName, Value: a.sign(ro, exp.Unix()), Path: "/", Expires: exp,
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

func (a *auth) check(pw string) role {
	isAdmin := len(a.admin) > 0 && subtle.ConstantTimeCompare([]byte(pw), a.admin) == 1
	isVisitor := subtle.ConstantTimeCompare([]byte(pw), a.password) == 1
	switch {
	case isAdmin:
		return roleAdmin
	case isVisitor:
		return roleVisitor
	}
	return roleNone
}

func (a *auth) handleLogout(w http.ResponseWriter, r *http.Request) {
	http.SetCookie(w, &http.Cookie{Name: cookieName, Value: "", Path: "/", MaxAge: -1, HttpOnly: true})
	http.Redirect(w, r, "/login", http.StatusSeeOther)
}

// require lets logged-in visitors through (with their role in the context); pages redirect to /login,
// everything else gets 401.
func (a *auth) require(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if ro := a.role(r, time.Now()); ro != roleNone {
			next.ServeHTTP(w, r.WithContext(context.WithValue(r.Context(), roleKey{}, ro)))
			return
		}
		if r.Method == http.MethodGet && r.Header.Get("Upgrade") == "" {
			http.Redirect(w, r, "/login?next="+template.URLQueryEscaper(r.URL.RequestURI()), http.StatusSeeOther)
			return
		}
		http.Error(w, "niet ingelogd", http.StatusUnauthorized)
	})
}

func (a *auth) requireAdmin(next http.Handler) http.Handler {
	return a.require(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if roleOf(r) != roleAdmin {
			http.Error(w, "alleen voor beheerders", http.StatusForbidden)
			return
		}
		next.ServeHTTP(w, r)
	}))
}
