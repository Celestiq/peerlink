// Command rendezvous is the PeerLink Rendezvous Server (RS).
//
// Phase 3 scope: a TCP listener wired into the RS core (rendezvous/internal/rs)
// — register/connect-request/notify/approve/deny/candidate-exchange/heartbeat
// handling against an in-memory Directory + SessionStore. See
// docs/WIRE_PROTOCOL.md for the wire format.
package main

import (
	"context"
	"flag"
	"log/slog"
	"net"
	"os"
	"os/signal"
	"syscall"

	"peerlink/rendezvous/internal/rs"
)

func main() {
	addr := flag.String("addr", ":9000", "TCP address for the RS control channel to listen on")
	flag.Parse()

	logger := slog.New(slog.NewJSONHandler(os.Stdout, nil))

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	lc := net.ListenConfig{}
	ln, err := lc.Listen(ctx, "tcp", *addr)
	if err != nil {
		logger.Error("listen failed", "addr", *addr, "err", err)
		os.Exit(1)
	}
	logger.Info("rendezvous server listening", "addr", *addr)

	go func() {
		<-ctx.Done()
		ln.Close()
	}()

	srv := rs.NewServer(logger, rs.NewMemoryDirectory(), rs.NewMemorySessionStore())
	if err := srv.Serve(ln); err != nil {
		logger.Error("serve failed", "err", err)
		os.Exit(1)
	}
	logger.Info("listener closed, shutting down")
}
