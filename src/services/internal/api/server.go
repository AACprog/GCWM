package api

import (
	"encoding/json"
	"fmt"
	"io"
	"net/http"

	"gcwm/services/internal/apps"
	"gcwm/services/internal/power"
	"gcwm/services/internal/sysinfo"
	"gcwm/services/internal/windows"
)

type Server struct {
	Windows windows.Service
	Apps    apps.Service
	System  sysinfo.Service
	Power   power.Service
}

func (s Server) Routes() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /healthz", func(response http.ResponseWriter, _ *http.Request) {
		writeJSON(response, http.StatusOK, map[string]string{"status": "ok"})
	})
	mux.HandleFunc("GET /v1/compositor/status", s.compositorStatus)
	mux.HandleFunc("POST /v1/workspaces/switch", s.switchWorkspace)
	mux.HandleFunc("POST /v1/windows/workspace", s.moveWindowToWorkspace)
	mux.HandleFunc("POST /v1/windows/resize", s.resizeWindow)
	mux.HandleFunc("POST /v1/windows/resize-by", s.resizeWindowBy)
	mux.HandleFunc("POST /v1/windows/float", s.floatWindow)
	mux.HandleFunc("POST /v1/windows/tile", s.tileWindow)
	mux.HandleFunc("POST /v1/windows/swap", s.swapWindow)
	mux.HandleFunc("POST /v1/windows/stack/resize", s.resizeStack)
	mux.HandleFunc("POST /v1/apps", s.launchApp)
	mux.HandleFunc("GET /v1/system", s.systemInfo)
	mux.HandleFunc("POST /v1/power", s.powerAction)
	return mux
}

func (s Server) compositorStatus(response http.ResponseWriter, request *http.Request) {
	status, err := s.Windows.Status(request.Context())
	if err != nil {
		writeError(response, http.StatusBadGateway, err)
		return
	}
	writeJSON(response, http.StatusOK, map[string]string{"status": status})
}

func (s Server) switchWorkspace(response http.ResponseWriter, request *http.Request) {
	var body struct {
		Workspace int `json:"workspace"`
	}
	if err := decodeJSON(response, request, &body); err != nil {
		writeError(response, http.StatusBadRequest, err)
		return
	}
	if body.Workspace < 1 || body.Workspace > 9 {
		writeError(response, http.StatusBadRequest, fmt.Errorf("workspace must be between 1 and 9"))
		return
	}
	if err := s.Windows.SwitchWorkspace(request.Context(), body.Workspace); err != nil {
		writeError(response, http.StatusBadGateway, err)
		return
	}
	writeJSON(response, http.StatusOK, map[string]any{
		"status": "ok", "workspace": body.Workspace,
	})
}

func (s Server) moveWindowToWorkspace(response http.ResponseWriter, request *http.Request) {
	var body struct {
		Workspace int `json:"workspace"`
	}
	if err := decodeJSON(response, request, &body); err != nil {
		writeError(response, http.StatusBadRequest, err)
		return
	}
	if body.Workspace < 1 || body.Workspace > 9 {
		writeError(response, http.StatusBadRequest, fmt.Errorf("workspace must be between 1 and 9"))
		return
	}
	if err := s.Windows.MoveFocusedToWorkspace(request.Context(), body.Workspace); err != nil {
		writeError(response, http.StatusBadGateway, err)
		return
	}
	writeJSON(response, http.StatusOK, map[string]any{
		"status": "ok", "workspace": body.Workspace,
	})
}

func (s Server) resizeWindow(response http.ResponseWriter, request *http.Request) {
	var body struct {
		Width  int `json:"width"`
		Height int `json:"height"`
	}
	if err := decodeJSON(response, request, &body); err != nil {
		writeError(response, http.StatusBadRequest, err)
		return
	}
	if body.Width < 1 || body.Width > 16384 || body.Height < 1 || body.Height > 16384 {
		writeError(response, http.StatusBadRequest,
			fmt.Errorf("width and height must be between 1 and 16384"))
		return
	}
	if err := s.Windows.ResizeFocused(request.Context(), body.Width, body.Height); err != nil {
		writeError(response, http.StatusBadGateway, err)
		return
	}
	writeJSON(response, http.StatusOK, map[string]any{
		"status": "ok", "width": body.Width, "height": body.Height, "floating": true,
	})
}

func (s Server) resizeWindowBy(response http.ResponseWriter, request *http.Request) {
	var body struct {
		DeltaWidth  int `json:"delta_width"`
		DeltaHeight int `json:"delta_height"`
	}
	if err := decodeJSON(response, request, &body); err != nil {
		writeError(response, http.StatusBadRequest, err)
		return
	}
	if body.DeltaWidth < -16384 || body.DeltaWidth > 16384 ||
		body.DeltaHeight < -16384 || body.DeltaHeight > 16384 {
		writeError(response, http.StatusBadRequest,
			fmt.Errorf("width and height deltas must be between -16384 and 16384"))
		return
	}
	if err := s.Windows.ResizeFocusedBy(request.Context(), body.DeltaWidth, body.DeltaHeight); err != nil {
		writeError(response, http.StatusBadGateway, err)
		return
	}
	writeJSON(response, http.StatusOK, map[string]any{
		"status": "ok", "delta_width": body.DeltaWidth, "delta_height": body.DeltaHeight,
		"floating": true,
	})
}

func (s Server) floatWindow(response http.ResponseWriter, request *http.Request) {
	if err := s.Windows.FloatFocused(request.Context()); err != nil {
		writeError(response, http.StatusBadGateway, err)
		return
	}
	writeJSON(response, http.StatusOK, map[string]string{"status": "ok"})
}

func (s Server) tileWindow(response http.ResponseWriter, request *http.Request) {
	if err := s.Windows.TileFocused(request.Context()); err != nil {
		writeError(response, http.StatusBadGateway, err)
		return
	}
	writeJSON(response, http.StatusOK, map[string]any{"status": "ok", "floating": false})
}

func (s Server) swapWindow(response http.ResponseWriter, request *http.Request) {
	var body struct {
		Direction string `json:"direction"`
	}
	if err := decodeJSON(response, request, &body); err != nil {
		writeError(response, http.StatusBadRequest, err)
		return
	}
	if body.Direction != "next" && body.Direction != "previous" {
		writeError(response, http.StatusBadRequest,
			fmt.Errorf("direction must be next or previous"))
		return
	}
	if err := s.Windows.SwapFocused(request.Context(), body.Direction); err != nil {
		writeError(response, http.StatusBadGateway, err)
		return
	}
	writeJSON(response, http.StatusOK, map[string]string{
		"status": "ok", "direction": body.Direction,
	})
}

func (s Server) resizeStack(response http.ResponseWriter, request *http.Request) {
	var body struct {
		Direction string `json:"direction"`
	}
	if err := decodeJSON(response, request, &body); err != nil {
		writeError(response, http.StatusBadRequest, err)
		return
	}
	if body.Direction != "increase" && body.Direction != "decrease" {
		writeError(response, http.StatusBadRequest,
			fmt.Errorf("direction must be increase or decrease"))
		return
	}
	if err := s.Windows.ResizeStack(request.Context(), body.Direction); err != nil {
		writeError(response, http.StatusBadGateway, err)
		return
	}
	writeJSON(response, http.StatusOK, map[string]string{
		"status": "ok", "direction": body.Direction,
	})
}

func (s Server) launchApp(response http.ResponseWriter, request *http.Request) {
	var body struct {
		Command string   `json:"command"`
		Args    []string `json:"args"`
	}
	if err := decodeJSON(response, request, &body); err != nil {
		writeError(response, http.StatusBadRequest, err)
		return
	}
	result, err := s.Apps.Launch(body.Command, body.Args)
	if err != nil {
		writeError(response, http.StatusUnprocessableEntity, err)
		return
	}
	writeJSON(response, http.StatusAccepted, result)
}

func (s Server) systemInfo(response http.ResponseWriter, request *http.Request) {
	snapshot, err := s.System.Collect(request.Context())
	if err != nil {
		writeError(response, http.StatusInternalServerError, err)
		return
	}
	writeJSON(response, http.StatusOK, snapshot)
}

func (s Server) powerAction(response http.ResponseWriter, request *http.Request) {
	var body struct {
		Action string `json:"action"`
	}
	if err := decodeJSON(response, request, &body); err != nil {
		writeError(response, http.StatusBadRequest, err)
		return
	}
	switch body.Action {
	case "suspend", "hibernate", "reboot", "poweroff":
	default:
		writeError(response, http.StatusBadRequest,
			fmt.Errorf("action must be suspend, hibernate, reboot, or poweroff"))
		return
	}
	if err := s.Power.Execute(request.Context(), body.Action); err != nil {
		writeError(response, http.StatusInternalServerError, err)
		return
	}
	writeJSON(response, http.StatusAccepted, map[string]string{
		"status": "accepted", "action": body.Action,
	})
}

func decodeJSON(response http.ResponseWriter, request *http.Request, destination any) error {
	request.Body = http.MaxBytesReader(response, request.Body, 65536)
	decoder := json.NewDecoder(request.Body)
	decoder.DisallowUnknownFields()
	if err := decoder.Decode(destination); err != nil {
		return fmt.Errorf("invalid JSON body: %w", err)
	}
	var extra any
	if err := decoder.Decode(&extra); err != io.EOF {
		return fmt.Errorf("request body must contain one JSON object")
	}
	return nil
}

func writeError(response http.ResponseWriter, status int, err error) {
	writeJSON(response, status, map[string]string{"error": err.Error()})
}

func writeJSON(response http.ResponseWriter, status int, value any) {
	response.Header().Set("Content-Type", "application/json")
	response.WriteHeader(status)
	_ = json.NewEncoder(response).Encode(value)
}
