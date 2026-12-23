package power

import (
	"context"
	"fmt"
	"os/exec"
	"strings"
	"time"
)

var actions = map[string]struct{}{
	"suspend":   {},
	"hibernate": {},
	"reboot":    {},
	"poweroff":  {},
}

type Service struct{}

func (Service) Execute(ctx context.Context, action string) error {
	if _, ok := actions[action]; !ok {
		return fmt.Errorf("action must be suspend, hibernate, reboot, or poweroff")
	}
	path, err := exec.LookPath("systemctl")
	if err != nil {
		return fmt.Errorf("find systemctl: %w", err)
	}
	commandContext, cancel := context.WithTimeout(ctx, 15*time.Second)
	defer cancel()
	output, err := exec.CommandContext(commandContext, path, action).CombinedOutput()
	if err != nil {
		message := strings.TrimSpace(string(output))
		if message != "" {
			return fmt.Errorf("systemctl %s: %s", action, message)
		}
		return fmt.Errorf("systemctl %s: %w", action, err)
	}
	return nil
}
