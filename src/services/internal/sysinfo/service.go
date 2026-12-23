package sysinfo

import (
	"bufio"
	"context"
	"fmt"
	"os"
	"runtime"
	"strconv"
	"strings"
	"time"
)

type Snapshot struct {
	Timestamp     time.Time `json:"timestamp"`
	Hostname      string    `json:"hostname"`
	Platform      string    `json:"platform"`
	CPU           CPU       `json:"cpu"`
	Memory        Memory    `json:"memory"`
	LoadAverage   Load      `json:"load_average"`
	UptimeSeconds float64   `json:"uptime_seconds"`
}

type CPU struct {
	UsagePercent float64 `json:"usage_percent"`
	LogicalCores int     `json:"logical_cores"`
}

type Memory struct {
	TotalBytes     uint64  `json:"total_bytes"`
	UsedBytes      uint64  `json:"used_bytes"`
	AvailableBytes uint64  `json:"available_bytes"`
	UsagePercent   float64 `json:"usage_percent"`
}

type Load struct {
	One     float64 `json:"one"`
	Five    float64 `json:"five"`
	Fifteen float64 `json:"fifteen"`
}

type Service struct {
	SampleInterval time.Duration
}

func (s Service) Collect(ctx context.Context) (Snapshot, error) {
	interval := s.SampleInterval
	if interval <= 0 {
		interval = 150 * time.Millisecond
	}
	firstIdle, firstTotal, err := readCPU()
	if err != nil {
		return Snapshot{}, err
	}
	timer := time.NewTimer(interval)
	defer timer.Stop()
	select {
	case <-ctx.Done():
		return Snapshot{}, ctx.Err()
	case <-timer.C:
	}
	secondIdle, secondTotal, err := readCPU()
	if err != nil {
		return Snapshot{}, err
	}
	if secondTotal <= firstTotal {
		return Snapshot{}, fmt.Errorf("CPU counters did not advance")
	}
	idleDelta := secondIdle - firstIdle
	totalDelta := secondTotal - firstTotal
	usage := 0.0
	if totalDelta > idleDelta {
		usage = float64(totalDelta-idleDelta) / float64(totalDelta) * 100
	}

	memory, err := readMemory()
	if err != nil {
		return Snapshot{}, err
	}
	load, err := readLoad()
	if err != nil {
		return Snapshot{}, err
	}
	uptime, err := readUptime()
	if err != nil {
		return Snapshot{}, err
	}
	hostname, err := os.Hostname()
	if err != nil {
		return Snapshot{}, fmt.Errorf("read hostname: %w", err)
	}
	return Snapshot{
		Timestamp: time.Now().UTC(),
		Hostname:  hostname,
		Platform:  runtime.GOOS,
		CPU: CPU{
			UsagePercent: usage,
			LogicalCores: runtime.NumCPU(),
		},
		Memory:        memory,
		LoadAverage:   load,
		UptimeSeconds: uptime,
	}, nil
}

func readCPU() (uint64, uint64, error) {
	file, err := os.Open("/proc/stat")
	if err != nil {
		return 0, 0, fmt.Errorf("open CPU statistics: %w", err)
	}
	defer file.Close()
	scanner := bufio.NewScanner(file)
	if !scanner.Scan() {
		if err := scanner.Err(); err != nil {
			return 0, 0, fmt.Errorf("read CPU statistics: %w", err)
		}
		return 0, 0, fmt.Errorf("CPU statistics are empty")
	}
	fields := strings.Fields(scanner.Text())
	if len(fields) < 9 || fields[0] != "cpu" {
		return 0, 0, fmt.Errorf("unexpected CPU statistics format")
	}
	values := make([]uint64, 8)
	var total uint64
	for index := range values {
		value, err := strconv.ParseUint(fields[index+1], 10, 64)
		if err != nil {
			return 0, 0, fmt.Errorf("parse CPU statistics: %w", err)
		}
		values[index] = value
		total += value
	}
	return values[3] + values[4], total, nil
}

func readMemory() (Memory, error) {
	file, err := os.Open("/proc/meminfo")
	if err != nil {
		return Memory{}, fmt.Errorf("open memory statistics: %w", err)
	}
	defer file.Close()
	values := make(map[string]uint64)
	scanner := bufio.NewScanner(file)
	for scanner.Scan() {
		fields := strings.Fields(scanner.Text())
		if len(fields) < 2 {
			continue
		}
		key := strings.TrimSuffix(fields[0], ":")
		if key != "MemTotal" && key != "MemAvailable" {
			continue
		}
		value, err := strconv.ParseUint(fields[1], 10, 64)
		if err != nil {
			return Memory{}, fmt.Errorf("parse memory statistic %s: %w", key, err)
		}
		values[key] = value * 1024
	}
	if err := scanner.Err(); err != nil {
		return Memory{}, fmt.Errorf("read memory statistics: %w", err)
	}
	total := values["MemTotal"]
	available := values["MemAvailable"]
	if total == 0 || available > total {
		return Memory{}, fmt.Errorf("invalid memory statistics")
	}
	used := total - available
	return Memory{
		TotalBytes:     total,
		UsedBytes:      used,
		AvailableBytes: available,
		UsagePercent:   float64(used) / float64(total) * 100,
	}, nil
}

func readLoad() (Load, error) {
	content, err := os.ReadFile("/proc/loadavg")
	if err != nil {
		return Load{}, fmt.Errorf("read load average: %w", err)
	}
	fields := strings.Fields(string(content))
	if len(fields) < 3 {
		return Load{}, fmt.Errorf("unexpected load average format")
	}
	values := [3]float64{}
	for index := range values {
		value, err := strconv.ParseFloat(fields[index], 64)
		if err != nil {
			return Load{}, fmt.Errorf("parse load average: %w", err)
		}
		values[index] = value
	}
	return Load{One: values[0], Five: values[1], Fifteen: values[2]}, nil
}

func readUptime() (float64, error) {
	content, err := os.ReadFile("/proc/uptime")
	if err != nil {
		return 0, fmt.Errorf("read uptime: %w", err)
	}
	fields := strings.Fields(string(content))
	if len(fields) == 0 {
		return 0, fmt.Errorf("uptime is empty")
	}
	uptime, err := strconv.ParseFloat(fields[0], 64)
	if err != nil {
		return 0, fmt.Errorf("parse uptime: %w", err)
	}
	return uptime, nil
}
