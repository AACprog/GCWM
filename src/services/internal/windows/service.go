package windows

import (
	"context"
	"fmt"

	"gcwm/services/internal/compositor"
)

type Service struct {
	Compositor compositor.Client
}

func (s Service) ResizeFocused(ctx context.Context, width, height int) error {
	if width < 1 || width > 16384 || height < 1 || height > 16384 {
		return fmt.Errorf("width and height must be between 1 and 16384")
	}
	_, err := s.Compositor.Command(ctx, fmt.Sprintf("resize %d %d", width, height))
	return err
}

func (s Service) ResizeFocusedBy(ctx context.Context, deltaWidth, deltaHeight int) error {
	if deltaWidth < -16384 || deltaWidth > 16384 || deltaHeight < -16384 || deltaHeight > 16384 {
		return fmt.Errorf("width and height deltas must be between -16384 and 16384")
	}
	_, err := s.Compositor.Command(ctx, fmt.Sprintf("resize-by %d %d", deltaWidth, deltaHeight))
	return err
}

func (s Service) FloatFocused(ctx context.Context) error {
	_, err := s.Compositor.Command(ctx, "float")
	return err
}

func (s Service) TileFocused(ctx context.Context) error {
	_, err := s.Compositor.Command(ctx, "tile")
	return err
}

func (s Service) SwapFocused(ctx context.Context, direction string) error {
	var command string
	switch direction {
	case "next":
		command = "swap-next"
	case "previous":
		command = "swap-prev"
	default:
		return fmt.Errorf("direction must be next or previous")
	}
	_, err := s.Compositor.Command(ctx, command)
	return err
}

func (s Service) ResizeStack(ctx context.Context, direction string) error {
	var command string
	switch direction {
	case "increase":
		command = "stack-increase"
	case "decrease":
		command = "stack-decrease"
	default:
		return fmt.Errorf("direction must be increase or decrease")
	}
	_, err := s.Compositor.Command(ctx, command)
	return err
}

func (s Service) SwitchWorkspace(ctx context.Context, workspace int) error {
	if workspace < 1 || workspace > 9 {
		return fmt.Errorf("workspace must be between 1 and 9")
	}
	_, err := s.Compositor.Command(ctx, fmt.Sprintf("workspace %d", workspace))
	return err
}

func (s Service) MoveFocusedToWorkspace(ctx context.Context, workspace int) error {
	if workspace < 1 || workspace > 9 {
		return fmt.Errorf("workspace must be between 1 and 9")
	}
	_, err := s.Compositor.Command(ctx, fmt.Sprintf("move-to-workspace %d", workspace))
	return err
}

func (s Service) Status(ctx context.Context) (string, error) {
	response, err := s.Compositor.Command(ctx, "status")
	if err != nil {
		return "", err
	}
	return response, nil
}
