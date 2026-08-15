// Command rendezvous is the PeerLink Rendezvous Server (RS).
//
// Phase 0 scope: a bare TCP listener that accepts and logs connections.
// Wire protocol handling (register/connect-request/notify/approve/deny/
// candidate-exchange/heartbeat) lands in later phases.
package main

import (
	"context"
	"errors"
	"flag"
	"log/slog"
	"net"
	"os"
	"os/signal"
	"syscall"
)

func main() {
	addr := flag.String("addr", ":7777", "TCP address for the RS control channel to listen on")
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

	for {
		conn, err := ln.Accept()
		if err != nil {
			if errors.Is(err, net.ErrClosed) {
				logger.Info("listener closed, shutting down")
				return
			}
			logger.Error("accept failed", "err", err)
			continue
		}
		logger.Info("connection accepted", "remote", conn.RemoteAddr().String())
		conn.Close()
	}
}
