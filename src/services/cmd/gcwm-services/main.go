package main

import (
	"context"
	"errors"
	"flag"
	"log"
	"net/http"
	"os"
	"os/signal"
	"syscall"
	"time"

	"gcwm/services/internal/api"
	"gcwm/services/internal/compositor"
	"gcwm/services/internal/windows"
)

func main() {
	defaultAddress := os.Getenv("GCWM_SERVICE_ADDR")
	if defaultAddress == "" {
		defaultAddress = "127.0.0.1:8765"
	}
	address := flag.String("addr", defaultAddress, "HTTP listen address")
	socket := flag.String("socket", os.Getenv("GCWM_SOCKET"), "compositor Unix datagram socket")
	flag.Parse()

	compositorClient := compositor.Client{SocketPath: *socket}
	application := api.Server{
		Windows: windows.Service{Compositor: compositorClient},
	}
	httpServer := &http.Server{
		Addr:              *address,
		Handler:           application.Routes(),
		ReadHeaderTimeout: 5 * time.Second,
		ReadTimeout:       10 * time.Second,
		WriteTimeout:      20 * time.Second,
		IdleTimeout:       60 * time.Second,
	}

	signals, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	errorsFromServer := make(chan error, 1)
	go func() {
		log.Printf("GCWM services listening on http://%s", *address)
		errorsFromServer <- httpServer.ListenAndServe()
	}()

	select {
	case <-signals.Done():
		shutdownContext, cancel := context.WithTimeout(context.Background(), 5*time.Second)
		defer cancel()
		if err := httpServer.Shutdown(shutdownContext); err != nil {
			log.Printf("HTTP shutdown: %v", err)
		}
		if err := <-errorsFromServer; err != nil && !errors.Is(err, http.ErrServerClosed) {
			log.Printf("HTTP server: %v", err)
		}
	case err := <-errorsFromServer:
		if !errors.Is(err, http.ErrServerClosed) {
			log.Fatal(err)
		}
	}
}
