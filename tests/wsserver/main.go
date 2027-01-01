// SPDX-License-Identifier: GPL-2.0-or-later

// Command wsserver is the server tests/connection_test.cpp drives. It listens
// on loopback, takes one command a line on stdin, writes one line on stdout for
// each thing it sees, and ends with its stdin. The websocket side is by hand,
// since the tests send what a library would not. Its tokens are made up, so it
// prints them.
package main

import (
	"bufio"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha1"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/base64"
	"encoding/binary"
	"encoding/pem"
	"fmt"
	"hash/fnv"
	"io"
	"log"
	"math/big"
	"net"
	"net/http"
	"os"
	"strconv"
	"strings"
	"sync"
	"time"
)

type server struct {
	mu      sync.Mutex
	conn    net.Conn
	status  int // for the next upgrades, 0 to accept
	stalled chan struct{}
	gate    chan struct{}
	link    answer
	poll    answer
	remove  answer
	hang    bool
}

type answer struct {
	status int
	body   string
}

var out sync.Mutex

func say(format string, args ...any) {
	out.Lock()
	defer out.Unlock()
	fmt.Printf(format+"\n", args...)
}

func main() {
	s := &server{
		link:   answer{200, `{"device":"device-secret","code":"ABCD2345","url":"https://pages.example/obs-link?t=page","interval":2}`},
		poll:   answer{202, `{"status":"waiting"}`},
		remove: answer{204, ""},
	}
	mux := http.NewServeMux()
	mux.HandleFunc("GET /obs/agent", s.agent)
	mux.HandleFunc("POST /api/obs/link", func(w http.ResponseWriter, r *http.Request) {
		say("start")
		s.answer(w, &s.link)
	})
	mux.HandleFunc("POST /api/obs/link/poll", func(w http.ResponseWriter, r *http.Request) {
		b, _ := io.ReadAll(io.LimitReader(r.Body, 1024))
		say("poll %s %s", r.Header.Get("Content-Type"), b)
		s.answer(w, &s.poll)
	})
	mux.HandleFunc("DELETE /api/obs/agent", func(w http.ResponseWriter, r *http.Request) {
		say("remove %s", r.Header.Get("Authorization"))
		s.answer(w, &s.remove)
	})
	mux.HandleFunc("/elsewhere", func(w http.ResponseWriter, r *http.Request) { say("followed %s", r.Header.Get("Authorization")) })

	if len(os.Args) > 1 && os.Args[1] == "tls" {
		cert, err := certificate(os.Args[2])
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		ln, err := tls.Listen("tcp", "127.0.0.1:0", &tls.Config{Certificates: []tls.Certificate{cert}})
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		_, port, _ := net.SplitHostPort(ln.Addr().String())
		say("listening %s", port)
		hs := &http.Server{Handler: mux, ErrorLog: log.New(io.Discard, "", 0)}
		go func() { _ = hs.Serve(ln) }()
	} else {
		ln, err := net.Listen("tcp", "127.0.0.1:0")
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		_, port, _ := net.SplitHostPort(ln.Addr().String())
		say("listening %s", port)
		go func() { _ = http.Serve(ln, mux) }()
	}

	in := bufio.NewScanner(os.Stdin)
	for in.Scan() {
		cmd, rest, _ := strings.Cut(in.Text(), " ")
		s.command(cmd, rest)
		say("did %s", in.Text())
	}
}

// certificate makes a throwaway CA, writes its certificate to caFile, and
// gives a certificate it signed for 127.0.0.1 alone.
func certificate(caFile string) (tls.Certificate, error) {
	var none tls.Certificate
	caKey, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		return none, err
	}
	ca := &x509.Certificate{
		SerialNumber: big.NewInt(1), Subject: pkix.Name{CommonName: "charmy-obs test CA"},
		NotBefore: time.Now().Add(-time.Hour), NotAfter: time.Now().Add(time.Hour),
		IsCA: true, BasicConstraintsValid: true, KeyUsage: x509.KeyUsageCertSign,
	}
	caDER, err := x509.CreateCertificate(rand.Reader, ca, ca, &caKey.PublicKey, caKey)
	if err != nil {
		return none, err
	}
	if err := os.WriteFile(caFile, pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: caDER}), 0o600); err != nil {
		return none, err
	}
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		return none, err
	}
	leaf := &x509.Certificate{
		SerialNumber: big.NewInt(2), Subject: pkix.Name{CommonName: "charmy-obs test"},
		NotBefore: ca.NotBefore, NotAfter: ca.NotAfter,
		KeyUsage: x509.KeyUsageDigitalSignature, ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
		IPAddresses: []net.IP{net.IPv4(127, 0, 0, 1)},
	}
	leafDER, err := x509.CreateCertificate(rand.Reader, leaf, ca, &key.PublicKey, caKey)
	if err != nil {
		return none, err
	}
	return tls.Certificate{Certificate: [][]byte{leafDER}, PrivateKey: key}, nil
}

// wait holds an answer while the gate is shut.
func (s *server) wait() {
	s.mu.Lock()
	gate := s.gate
	s.mu.Unlock()
	if gate != nil {
		<-gate
	}
}

func (s *server) answer(w http.ResponseWriter, a *answer) {
	if a == &s.poll {
		s.wait()
	}
	s.mu.Lock()
	hang, got := s.hang, *a
	s.mu.Unlock()
	if hang {
		time.Sleep(time.Hour)
	}
	if got.status >= 300 && got.status < 400 {
		w.Header().Set("Location", "/elsewhere")
	}
	w.WriteHeader(got.status)
	_, _ = io.WriteString(w, got.body)
}

func (s *server) command(cmd, rest string) {
	s.mu.Lock()
	defer s.mu.Unlock()
	set := func(a *answer) {
		st, body, _ := strings.Cut(rest, " ")
		a.status, _ = strconv.Atoi(st)
		a.body = body
	}
	switch cmd {
	case "status":
		s.status, _ = strconv.Atoi(rest)
		return
	case "link":
		set(&s.link)
		return
	case "poll":
		set(&s.poll)
		return
	case "remove":
		set(&s.remove)
		return
	case "hang":
		s.hang = true
		return
	case "shut": // dials and polls wait until open
		s.gate = make(chan struct{})
		return
	case "open":
		close(s.gate)
		s.gate = nil
		return
	case "stall":
		s.stalled = make(chan struct{})
		return
	case "resume":
		close(s.stalled)
		s.stalled = nil
		return
	}
	if s.conn == nil {
		say("no connection")
		return
	}
	switch cmd {
	case "ping":
		s.frame(0x81, []byte(`{"type":"ping"}`))
	case "text":
		s.frame(0x81, []byte(rest))
	case "bytes": // a text message of so many bytes, padded JSON ping
		n, _ := strconv.Atoi(rest)
		msg := `{"type":"ping"}`
		s.frame(0x81, []byte(msg+strings.Repeat(" ", n-len(msg))))
	case "fragments": // a ping message in three, with a control ping between
		s.frame(0x01, []byte(`{"type":`))
		s.frame(0x89, []byte("between"))
		s.frame(0x00, []byte(`"pi`))
		s.frame(0x80, []byte(`ng"}`))
	case "fragbytes": // a message over the limit in frames under it
		s.frame(0x01, []byte(strings.Repeat(" ", 100*1024)))
		s.frame(0x00, []byte(strings.Repeat(" ", 100*1024)))
		s.frame(0x80, []byte(strings.Repeat(" ", 100*1024)))
	case "binary":
		s.frame(0x82, []byte("bin"))
	case "wsping":
		s.frame(0x89, []byte("hi"))
	case "close":
		code, _ := strconv.Atoi(rest)
		s.frame(0x88, binary.BigEndian.AppendUint16(nil, uint16(code)))
	case "drop":
		_ = s.conn.Close()
	}
}

func (s *server) frame(head byte, payload []byte) {
	b := []byte{head}
	switch n := len(payload); {
	case n < 126:
		b = append(b, byte(n))
	case n < 65536:
		b = binary.BigEndian.AppendUint16(append(b, 126), uint16(n))
	default:
		b = binary.BigEndian.AppendUint64(append(b, 127), uint64(n))
	}
	_ = s.conn.SetWriteDeadline(time.Now().Add(10 * time.Second))
	_, _ = s.conn.Write(append(b, payload...))
}

func (s *server) agent(w http.ResponseWriter, r *http.Request) {
	say("dial %s", r.Header.Get("Authorization"))
	s.wait()
	s.mu.Lock()
	status, hang := s.status, s.hang
	s.mu.Unlock()
	if hang {
		time.Sleep(time.Hour)
	}
	if status != 0 {
		if status >= 300 && status < 400 {
			w.Header().Set("Location", "/elsewhere")
		}
		http.Error(w, "no", status)
		return
	}
	sum := sha1.Sum([]byte(r.Header.Get("Sec-WebSocket-Key") + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))
	conn, rw, err := w.(http.Hijacker).Hijack()
	if err != nil {
		return
	}
	defer conn.Close()
	fmt.Fprintf(conn, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n",
		base64.StdEncoding.EncodeToString(sum[:]))
	s.mu.Lock()
	s.conn = conn
	s.mu.Unlock()
	say("open")
	s.read(rw.Reader)
	s.mu.Lock()
	if s.conn == conn {
		s.conn = nil
	}
	s.mu.Unlock()
	say("gone")
}

func (s *server) read(r *bufio.Reader) {
	for {
		var head [2]byte
		if _, err := io.ReadFull(r, head[:]); err != nil {
			return
		}
		n := uint64(head[1] & 0x7f)
		switch n {
		case 126:
			var b [2]byte
			if _, err := io.ReadFull(r, b[:]); err != nil {
				return
			}
			n = uint64(binary.BigEndian.Uint16(b[:]))
		case 127:
			var b [8]byte
			if _, err := io.ReadFull(r, b[:]); err != nil {
				return
			}
			n = binary.BigEndian.Uint64(b[:])
		}
		var mask [4]byte
		if _, err := io.ReadFull(r, mask[:]); err != nil || n > 1<<20 {
			return
		}
		payload := make([]byte, n)
		if _, err := io.ReadFull(r, payload); err != nil {
			return
		}
		for i := range payload {
			payload[i] ^= mask[i%4]
		}
		switch head[0] {
		case 0x81:
			if len(payload) > 1000 { // enough to tell it by
				h := fnv.New64a()
				_, _ = h.Write(payload)
				say("big %s %d %016x", payload[:26], len(payload), h.Sum64())
			} else {
				say("text %s", payload)
			}
		case 0x88:
			code := 0
			if len(payload) >= 2 {
				code = int(binary.BigEndian.Uint16(payload))
			}
			say("closed %d", code)
		case 0x8a:
			say("wspong %s", payload)
		default:
			say("frame %#x %d", head[0], n)
		}
		s.mu.Lock()
		stalled := s.stalled
		s.mu.Unlock()
		if stalled != nil {
			<-stalled
		}
	}
}
