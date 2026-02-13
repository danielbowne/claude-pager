#!/bin/bash
# Subscribe to the Claude status topic and print messages.
# Usage: ./scripts/test-subscribe.sh [host] [port]

MQTT_HOST="${1:-localhost}"
MQTT_PORT="${2:-1883}"
TOPIC="claude/status"

echo "Subscribing to $MQTT_HOST:$MQTT_PORT topic=$TOPIC"
echo "Waiting for messages... (Ctrl+C to quit)"
echo "---"

mosquitto_sub -h "$MQTT_HOST" -p "$MQTT_PORT" -t "$TOPIC" -v | while read -r line; do
    echo "$line" | sed 's/^claude\/status //' | jq . 2>/dev/null || echo "$line"
    echo "---"
done
