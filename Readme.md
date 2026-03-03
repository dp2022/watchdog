# Watchdog Daemon

A Linux daemon/application that periodically scans for BLE devices and triggers functions based on device presence.

## Features

- Can run as a daemon or regular application
- Scans for BLE devices every 30 seconds for 10 seconds
- Monitors specific device MAC addresses
- Triggers custom functions when devices are not found
- Supports both x86_64 and ARM (Raspberry Pi) architectures
- Full systemd integration
- Comprehensive logging

## Dependencies

Install required packages:

### Ubuntu/Debian:
```bash
sudo apt-get update
sudo apt-get install build-essential pkg-config libglib2.0-dev libgio2.0-cil-dev bluez
```

### Fedora/RHEL:
```bash
sudo dnf install gcc make pkg-config glib2-devel bluez
```

### Raspberry Pi OS:
```bash
sudo apt-get update
sudo apt-get install build-essential pkg-config libglib2.0-dev bluez
```

## Building

1. Check dependencies:
```bash
make check-deps
```

2. Build the program:
```bash
make
```

For debug build:
```bash
make debug
```

## Installation

### As a standalone program:
```bash
sudo make install
```

### As a systemd service:
```bash
sudo make service
```

## Configuration

Edit the source code to modify the target MAC addresses in the `target_macs` structure:

```c
static mac_list_t target_macs = {
    .mac_addresses = {
        "AA:BB:CC:DD:EE:FF",  // Your first device MAC
        "11:22:33:44:55:66",  // Your second device MAC
        // Add more MAC addresses as needed
    },
    .count = 2  // Update this to match the number of MACs
};
```

## Usage

### Running as a regular application:
```bash
sudo ./watchdog
```

### Running as a daemon:
```bash
sudo ./watchdog --daemon
```

### Using systemd service:
```bash
# Start the service
sudo systemctl start watchdog

# Stop the service
sudo systemctl stop watchdog

# Enable auto-start on boot
sudo systemctl enable watchdog

# Check service status
sudo systemctl status watchdog

# View logs
sudo journalctl -u watchdog -f
```

### Command line options:
- `-d, --daemon` - Run as daemon
- `-h, --help` - Show help message
- `-v, --version` - Show version information

## Logs

- When running as daemon: Uses syslog (viewable via `journalctl`)
- When running as application: Outputs to console
- All modes also write to: `/var/log/ble_scanner.log`

## How it works

1. **Scanning Cycle:**
   - Scans for BLE devices for 10 seconds
   - Sleeps for 30 seconds
   - Repeats continuously

2. **Device Detection Logic:**
   - If target device found: Reset counter, sleep 30s
   - If not found 1st time: Call `first_not_found_function()`
   - If not found 2nd time: Call `second_not_found_function()`
   - If not found 3+ times: No functions called (until device found again)

3. **Counter Reset:**
   - Counter resets to 0 when any target device is detected

## Customizing Alert Functions

Edit these functions in `watchdog.c`:

```c
static void first_not_found_function(void) {
    // Add your custom code here
    // Example: Send notification, trigger GPIO, etc.
}

static void second_not_found_function(void) {
    // Add your escalation code here
    // Example: Send SMS, execute script, etc.
}
```

## Finding Device MAC Addresses

To find MAC addresses of your BLE devices:

```bash
# Scan for all BLE devices
sudo hcitool lescan

# Or using bluetoothctl
sudo bluetoothctl
[bluetooth]# scan on
[bluetooth]# devices

# The output will show MAC addresses like:
# Device AA:BB:CC:DD:EE:FF DeviceName
```

## Example MAC Addresses

Common device types and their MAC prefixes:
- Apple devices often start with: `AC:23:3F`, `60:03:08`
- Samsung devices: `A0:6C:65`, `D0:22:BE`
- Xiaomi/Mi Band: `C8:0F:10`, `F4:B8:5E`
- Fitbit: `C0:E4:34`, `E8:78:29`

Note: MAC addresses are unique to each device. Replace the examples with your actual device MACs.

## Troubleshooting

### Bluetooth adapter not found:
```bash
# Check if Bluetooth service is running
sudo systemctl status bluetooth

# Start Bluetooth service
sudo systemctl start bluetooth

# List Bluetooth adapters
hciconfig -a
```

### Permission denied:
- Ensure you're running as root (sudo)
- Check if user is in `bluetooth` group:
```bash
sudo usermod -a -G bluetooth $USER
```

### D-Bus connection failed:
```bash
# Restart D-Bus service
sudo systemctl restart dbus

# Check D-Bus status
sudo systemctl status dbus
```

### Cannot find devices:
```bash
# Scan manually to verify Bluetooth is working
sudo hcitool lescan

# Check if adapter is up
sudo hciconfig hci0 up
```

## Development

### Project Structure:
- `watchdog.c` - Main source code
- `Makefile` - Build configuration
- PID file: `/run/watchdog.pid`
- Log file: `/var/log/watchdog.log`

### Adding New Features:

1. **Add more MAC addresses:** Modify `target_macs` structure and update the count
2. **Change timing:** Modify `SCAN_DURATION_SEC` and `SLEEP_DURATION_SEC`
3. **Add actions:** Implement code in `first_not_found_function()` and `second_not_found_function()`

### Building for specific architectures:

```bash
# For Raspberry Pi (32-bit)
make ARCH=armv7l

# For Raspberry Pi 4/5 (64-bit)
make ARCH=aarch64

# For x86_64
make ARCH=x86_64
```

## Uninstallation

```bash
sudo make uninstall
```

This will:
- Stop the service if running
- Remove the binary
- Remove the systemd service file
- Clean up PID files

## License

This software is provided as-is for educational and development purposes.

## Support

For issues related to:
- BlueZ: Check [BlueZ documentation](http://www.bluez.org/)
- D-Bus: Check [D-Bus documentation](https://www.freedesktop.org/wiki/Software/dbus/)
- systemd: Check your distribution's documentation
