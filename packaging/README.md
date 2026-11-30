# OpenAuto Packaging

This directory contains packaging resources for OpenAuto debian packages.

## Structure

```
packaging/
├── debian/          # Debian package maintenance scripts
│   ├── postinst    # Post-installation script
│   ├── prerm       # Pre-removal script
│   ├── postrm      # Post-removal script
│   └── preinst     # Pre-installation script
├── systemd/         # Systemd service files
│   ├── openauto-app.service        # Main OpenAuto head unit
│   └── openauto-btservice.service # Legacy Bluetooth service (disabled)
└── udev/            # Udev rules
    └── 99-openauto.rules          # Android device USB access rules
```

## Debian Scripts

### postinst
Executed after package installation. Performs:
- Reloads udev rules to apply Android device permissions
- Reloads systemd daemon
- Enables and starts openauto-app, and keeps the legacy openauto-btservice disabled

### prerm
Executed before package removal. Performs:
- Stops openauto-app and openauto-btservice systemd services

### postrm
Executed after package removal. Performs:
- On purge: disables systemd services and reloads daemon

### preinst
Executed before package installation. Currently a placeholder.

## Systemd Services

### openauto-app.service
Main service that runs the `autoapp` binary. Configured to:
- Start at boot (`multi-user.target`) and be enabled by the package
- Run as root from `/home/harleyyyu`, where `openauto.ini` lives
- Always restart after a crash (`Restart=always`, 2-second delay) with no
  start-rate limit
- Release DRM master cleanly on stop, so the next start can take the display

### openauto-btservice.service
Legacy standalone Bluetooth pairing service. Embedded Bluetooth in `autoapp`
replaced it, so the package installs the unit but leaves it disabled.

## Udev Rules

### 99-openauto.rules
Grants USB access permissions for Android devices using Android Auto. Includes:
- Common Android device vendor IDs (Google, Samsung, LG, etc.)
- Android Open Accessory (AOA) protocol devices
- Permissions: MODE="0666", GROUP="plugdev", TAG+="uaccess"

The high number (99) ensures these rules run after system default rules.

## Building Packages

The packaging files are automatically included when building debian packages with CPack:

```bash
mkdir -p build-release
cd build-release
cmake -DCMAKE_BUILD_TYPE=Release ..
make
cpack
```

This will create a `.deb` package that includes:
- Binaries in `/usr/bin/`
- Udev rules in `/lib/udev/rules.d/`
- Systemd services in `/lib/systemd/system/`
- Automatic service enablement on installation

## Manual Installation

If not using the debian package, you can manually install:

```bash
# Install udev rules
sudo cp packaging/udev/99-openauto.rules /lib/udev/rules.d/
sudo udevadm control --reload-rules
sudo udevadm trigger

# Install systemd services
sudo cp packaging/systemd/*.service /lib/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable openauto-app.service
sudo systemctl enable openauto-btservice.service

# Start services
sudo systemctl start openauto-app
sudo systemctl start openauto-btservice
```

## Testing

After installation, verify:

```bash
# Check udev rules are loaded
ls -l /lib/udev/rules.d/99-openauto.rules

# Check services are enabled
systemctl is-enabled openauto-app.service
systemctl is-enabled openauto-btservice.service

# Check services status
systemctl status openauto-app
systemctl status openauto-btservice

# View service logs
journalctl -u openauto-app -f
journalctl -u openauto-btservice -f
```

## Troubleshooting

### USB device not detected
1. Check udev rules are installed: `ls /lib/udev/rules.d/99-openauto.rules`
2. Reload udev: `sudo udevadm control --reload-rules && sudo udevadm trigger`
3. Check device vendor ID: `lsusb` and add to rules if needed

### Service not starting
1. Check service status: `systemctl status openauto-app`
2. View logs: `journalctl -u openauto-app -n 50`
3. Check binary exists: `which autoapp`
4. Verify dependencies are installed

### Bluetooth not pairing
1. Check bluetooth service: `systemctl status bluetooth`
2. Check btservice: `systemctl status openauto-btservice`
3. View logs: `journalctl -u openauto-btservice -n 50`
