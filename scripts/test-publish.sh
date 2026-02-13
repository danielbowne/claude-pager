#!/bin/bash
# Simulate a Claude Code Stop hook publishing to MQTT.
# Usage: ./scripts/test-publish.sh [host] [port]

MQTT_HOST="${1:-localhost}"
MQTT_PORT="${2:-1883}"
TOPIC="claude/status"

timestamp=$(date -u +"%Y-%m-%dT%H:%M:%SZ")

message=$(cat <<EOF
{
  "status": "waiting",
  "reason": "end_turn",
  "session": "test-session-1234",
  "timestamp": "$timestamp",
  "working_dir": "/home/user/projects/my-app",
  "todos": [
    {"subject": "Fix authentication bug", "status": "completed"},
    {"subject": "Add unit tests for auth module", "status": "in_progress"},
    {"subject": "Update API documentation", "status": "pending"},
    {"subject": "Deploy to staging", "status": "pending"}
  ]
}
EOF
)

echo "Publishing to $MQTT_HOST:$MQTT_PORT topic=$TOPIC"
echo "$message" | jq .

mosquitto_pub -h "$MQTT_HOST" -p "$MQTT_PORT" -t "$TOPIC" -m "$message"

echo "Done."
