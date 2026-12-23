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

func (s Service) TileFocused(ctx context.Context) error {
	_, err := s.Compositor.Command(ctx, "tile")
	return err
}

func (s Service) Status(ctx context.Context) (string, error) {
	response, err := s.Compositor.Command(ctx, "status")
	if err != nil {
		return "", err
	}
	return response, nil
}
