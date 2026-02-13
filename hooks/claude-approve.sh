#!/bin/bash
# Claude Code PreToolUse hook — publishes approval requests to MQTT
# and waits for a response from the ESP32 pager.

MQTT_HOST="${CLAUDE_PAGER_MQTT_HOST:-localhost}"
MQTT_PORT="${CLAUDE_PAGER_MQTT_PORT:-1883}"
MQTT_USER="${CLAUDE_PAGER_MQTT_USER:-}"
MQTT_PASS="${CLAUDE_PAGER_MQTT_PASS:-}"

REQ_TOPIC="claude/approval/request"
RES_TOPIC="claude/approval/response"
TIMEOUT=120  # seconds to wait for response

# Read hook payload from stdin
payload=$(cat)

tool_name=$(echo "$payload" | jq -r '.tool_name // "unknown"')
tool_input=$(echo "$payload" | jq -c '.tool_input // {}')

# Build auth flags
auth_flags=""
if [ -n "$MQTT_USER" ]; then
  auth_flags="-u $MQTT_USER"
  [ -n "$MQTT_PASS" ] && auth_flags="$auth_flags -P $MQTT_PASS"
fi

# Generate a unique request ID
req_id="req-$$-$(date +%s)"

# Build a human-readable summary and detail for each tool type
summary=""
detail=""
case "$tool_name" in
  Bash)
    # Use Claude's description if available, fall back to command
    summary=$(echo "$tool_input" | jq -r '.description // empty' | head -c 80)
    detail=$(echo "$tool_input" | jq -r '.command // ""' | head -c 200)
    [ -z "$summary" ] && summary="Run shell command"
    ;;
  Write)
    filepath=$(echo "$tool_input" | jq -r '.file_path // "unknown"')
    filename=$(basename "$filepath")
    summary="Create/overwrite file"
    detail="$filename → $filepath"
    ;;
  Edit)
    filepath=$(echo "$tool_input" | jq -r '.file_path // "unknown"')
    filename=$(basename "$filepath")
    old=$(echo "$tool_input" | jq -r '.old_string // ""' | head -c 60)
    summary="Edit file: $filename"
    detail="$filepath | replacing: $old"
    ;;
  Read)
    filepath=$(echo "$tool_input" | jq -r '.file_path // "unknown"')
    filename=$(basename "$filepath")
    summary="Read file: $filename"
    detail="$filepath"
    ;;
  Glob)
    pattern=$(echo "$tool_input" | jq -r '.pattern // "?"')
    summary="Search for files"
    detail="Pattern: $pattern"
    ;;
  Grep)
    pattern=$(echo "$tool_input" | jq -r '.pattern // "?"')
    summary="Search file contents"
    detail="Pattern: $pattern"
    ;;
  Task)
    desc=$(echo "$tool_input" | jq -r '.description // "?"')
    summary="Launch sub-agent"
    detail="$desc"
    ;;
  WebFetch)
    url=$(echo "$tool_input" | jq -r '.url // "?"')
    summary="Fetch URL"
    detail="$url"
    ;;
  *)
    summary="Use tool: $tool_name"
    detail=$(echo "$tool_input" | jq -c '.' | head -c 200)
    ;;
esac

timestamp=$(date -u +"%Y-%m-%dT%H:%M:%SZ")

# Publish the approval request
request=$(jq -n \
  --arg id "$req_id" \
  --arg tool "$tool_name" \
  --arg summary "$summary" \
  --arg detail "$detail" \
  --arg ts "$timestamp" \
  '{id: $id, tool: $tool, summary: $summary, detail: $detail, timestamp: $ts}')

mosquitto_pub -h "$MQTT_HOST" -p "$MQTT_PORT" $auth_flags \
  -t "$REQ_TOPIC" -m "$request" 2>/dev/null

# Wait for response on the response topic, filtering for our request ID
response=$(mosquitto_sub -h "$MQTT_HOST" -p "$MQTT_PORT" $auth_flags \
  -t "$RES_TOPIC" -C 1 -W "$TIMEOUT" 2>/dev/null)

if [ -z "$response" ]; then
  # Timeout — no response from pager, let Claude Code handle it normally
  exit 0
fi

resp_id=$(echo "$response" | jq -r '.id // ""')
decision=$(echo "$response" | jq -r '.decision // ""')

# Only act on responses matching our request
if [ "$resp_id" = "$req_id" ]; then
  if [ "$decision" = "approve" ]; then
    echo '{"decision": "approve"}'
  elif [ "$decision" = "deny" ]; then
    echo '{"decision": "deny", "reason": "Denied from Lloyd Pager 3000"}'
  fi
fi
