package apps

import (
	"fmt"
	"os/exec"
	"strings"
	"syscall"
)

type Result struct {
	PID     int    `json:"pid"`
	Command string `json:"command"`
}

type Service struct{}

func (Service) Launch(command string, args []string) (Result, error) {
	if strings.TrimSpace(command) == "" {
		return Result{}, fmt.Errorf("command cannot be empty")
	}
	path, err := exec.LookPath(command)
	if err != nil {
		return Result{}, fmt.Errorf("find application: %w", err)
	}

	process := exec.Command(path, args...)
	process.SysProcAttr = &syscall.SysProcAttr{Setsid: true}
	if err := process.Start(); err != nil {
		return Result{}, fmt.Errorf("launch application: %w", err)
	}
	pid := process.Process.Pid
	go func() {
		_ = process.Wait()
	}()
	return Result{PID: pid, Command: path}, nil
}
