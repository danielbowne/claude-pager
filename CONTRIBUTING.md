# Contributing to Lloyd Pager 3000

This started as a joke and became a real project. Contributions are welcome.

## Getting Started

1. Fork the repo
2. Create a branch from `main`
3. Make your changes
4. Open a PR — describe what you changed and why

## Development Setup

See the [README](README.md) for full setup instructions. The short version:

```bash
docker compose up -d              # Start MQTT broker
cp esp32/include/config.h.example esp32/include/config.h
# Edit config.h with your WiFi/MQTT settings
cd esp32 && pio run                # Build firmware
```

## Guidelines

- Keep it simple. This is a fun project, not enterprise software.
- Test your changes on actual hardware if you're touching the firmware.
- Don't commit credentials or personal info.
- If you're adding a new feature, update the README.

## Bug Reports

Use the issue templates. Include:
- What you expected
- What happened
- Your hardware (which ESP32 board, display driver)
- Serial monitor output if relevant

## Ideas Welcome

If you have a cool idea but don't want to build it, open an issue with the "enhancement" label. Some things on the wishlist:

- Sound/buzzer alerts
- Home Assistant integration
- Multiple Claude Code session support
- Web-based simulator for testing without hardware
- Other ESP32 board support
