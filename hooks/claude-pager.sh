#!/bin/bash
# Claude Code Stop hook — publishes status to MQTT

MQTT_HOST="${CLAUDE_PAGER_MQTT_HOST:-localhost}"
MQTT_PORT="${CLAUDE_PAGER_MQTT_PORT:-1883}"
MQTT_TOPIC="${CLAUDE_PAGER_MQTT_TOPIC:-claude/status}"
MQTT_USER="${CLAUDE_PAGER_MQTT_USER:-}"
MQTT_PASS="${CLAUDE_PAGER_MQTT_PASS:-}"

# Read hook payload from stdin
payload=$(cat)

stop_reason=$(echo "$payload" | jq -r '.stop_reason // "unknown"')
session_id=$(echo "$payload" | jq -r '.session_id // "unknown"')

# Build auth flags if credentials are set
auth_flags=""
if [ -n "$MQTT_USER" ]; then
  auth_flags="-u $MQTT_USER"
  if [ -n "$MQTT_PASS" ]; then
    auth_flags="$auth_flags -P $MQTT_PASS"
  fi
fi

# Gather environment info
timestamp=$(date -u +"%Y-%m-%dT%H:%M:%SZ")
cwd=$(pwd)

# Git branch
branch=$(git -C "$cwd" rev-parse --abbrev-ref HEAD 2>/dev/null || echo "")

# Read cached info from statusline (model, version, context)
info_file="/tmp/claude-pager-info.json"
if [ -f "$info_file" ]; then
  model=$(jq -r '.model // ""' "$info_file")
  version=$(jq -r '.version // ""' "$info_file")
  context_left=$(jq -r '.context_left // ""' "$info_file")
  # Prefer branch from cache if available
  cached_branch=$(jq -r '.branch // ""' "$info_file")
  [ -n "$cached_branch" ] && branch="$cached_branch"
else
  model=""
  version=""
  context_left=""
fi

message=$(jq -n \
  --arg status "waiting" \
  --arg reason "$stop_reason" \
  --arg session "$session_id" \
  --arg ts "$timestamp" \
  --arg dir "$cwd" \
  --arg branch "$branch" \
  --arg version "$version" \
  --arg model "$model" \
  --arg context "$context_left" \
  '{status: $status, reason: $reason, session: $session, timestamp: $ts, working_dir: $dir, branch: $branch, version: $version, model: $model, context_left: $context}')

# Publish to MQTT
mosquitto_pub -h "$MQTT_HOST" -p "$MQTT_PORT" $auth_flags \
  -t "$MQTT_TOPIC" -m "$message" 2>/dev/null

exit 0
