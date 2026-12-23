package compositor

import (
	"context"
	"fmt"
	"net"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"time"
)

var socketSequence atomic.Uint64

type Client struct {
	SocketPath string
}

func (c Client) Command(ctx context.Context, command string) (string, error) {
	if strings.TrimSpace(command) == "" {
		return "", fmt.Errorf("compositor command cannot be empty")
	}
	path, err := c.socketPath()
	if err != nil {
		return "", err
	}

	local := &net.UnixAddr{
		Name: fmt.Sprintf("@gcwm-services-%d-%d", os.Getpid(), socketSequence.Add(1)),
		Net:  "unixgram",
	}
	connection, err := net.ListenUnixgram("unixgram", local)
	if err != nil {
		return "", fmt.Errorf("create compositor IPC socket: %w", err)
	}
	defer connection.Close()

	deadline := time.Now().Add(2 * time.Second)
	if contextDeadline, ok := ctx.Deadline(); ok && contextDeadline.Before(deadline) {
		deadline = contextDeadline
	}
	if err := connection.SetDeadline(deadline); err != nil {
		return "", fmt.Errorf("set compositor IPC deadline: %w", err)
	}
	remote := &net.UnixAddr{Name: path, Net: "unixgram"}
	if _, err := connection.WriteToUnix([]byte(command), remote); err != nil {
		return "", fmt.Errorf("send compositor command: %w", err)
	}

	buffer := make([]byte, 16384)
	size, _, err := connection.ReadFromUnix(buffer)
	if err != nil {
		return "", fmt.Errorf("read compositor response: %w", err)
	}
	response := strings.TrimSpace(string(buffer[:size]))
	if strings.HasPrefix(response, "error ") {
		return "", fmt.Errorf("compositor: %s", strings.TrimPrefix(response, "error "))
	}
	if response != "ok" && !strings.HasPrefix(response, "ok ") {
		return "", fmt.Errorf("compositor returned an invalid response")
	}
	return response, nil
}

func (c Client) socketPath() (string, error) {
	if c.SocketPath != "" {
		return c.SocketPath, nil
	}
	if path := os.Getenv("GCWM_SOCKET"); path != "" {
		return path, nil
	}
	runtimeDirectory := os.Getenv("XDG_RUNTIME_DIR")
	display := os.Getenv("WAYLAND_DISPLAY")
	if runtimeDirectory == "" {
		return "", fmt.Errorf("XDG_RUNTIME_DIR is not set and no compositor socket was configured")
	}
	if display == "" {
		return "", fmt.Errorf("WAYLAND_DISPLAY is not set and no compositor socket was configured")
	}
	return filepath.Join(runtimeDirectory, "gcwm-"+display+".sock"), nil
}
