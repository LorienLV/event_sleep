# Event Sleep

A Linux command-line utility for event-based sleeping. Unlike traditional `sleep` commands that only support wall-clock time, `event_sleep` can also sleep based on hardware performance counter events like CPU instructions executed.

## Features

- **Wall-time sleep**: Sleep for a specified duration in seconds, milliseconds, microseconds, or nanoseconds
- **Perf event sleep**: Sleep until a specified number of hardware events (e.g., CPU instructions) have occurred
- **Process filtering**: Monitor specific processes or all processes system-wide
- **CPU filtering**: Restrict monitoring to specific CPUs
- **Kernel exclusion**: Option to exclude kernel-space events from perf counters

## Building

```bash
make
```

The binary will be generated at `build/event_sleep`.

## Installation

```bash
sudo make install
```

This installs the binary to `/usr/local/bin` by default. You can change the install prefix:

```bash
sudo make INSTALL_DIR=./opt install
```

## Uninstallation

```bash
sudo make uninstall
```

## Usage

To see the usage and available options:

```bash
event_sleep --help
```

## Examples

Sleep for 5 seconds (wall-clock time):

```bash
event_sleep -e wall-seconds -d 5
```

Sleep for 500 milliseconds:

```bash
event_sleep -e wall-milliseconds -d 500
```

Sleep until 1 billion CPU instructions have been executed across all processes in CPUs 0, 2, 3, 4, 5:

```bash
event_sleep -e instructions -d 1000000000 -c 0,2-5
```

Sleep until 1 million instructions executed by a specific process (PID 1234):

```bash
event_sleep -e instructions -d 1000000 -p 1234
```
