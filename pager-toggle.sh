#!/bin/bash
# Toggle Lloyd Pager 3000 hooks on/off in Claude Code settings

SETTINGS="$HOME/.claude/settings.json"
HOOK_PATH="/home/daniel.bowne/projects/dev/claude-pager/hooks"

if grep -q "claude-pager" "$SETTINGS" 2>/dev/null; then
  # Remove hooks
  jq 'del(.hooks.Stop[] | select(.hooks[].command | contains("claude-pager"))) |
      del(.hooks.PreToolUse[] | select(.hooks[].command | contains("claude-pager"))) |
      if (.hooks.Stop | length) == 0 then del(.hooks.Stop) else . end |
      if (.hooks.PreToolUse | length) == 0 then del(.hooks.PreToolUse) else . end |
      if (.hooks | length) == 0 then del(.hooks) else . end' \
    "$SETTINGS" > "$SETTINGS.tmp" && mv "$SETTINGS.tmp" "$SETTINGS"
  echo "Lloyd Pager 3000: OFF"
else
  # Add hooks
  jq --arg stop "$HOOK_PATH/claude-pager.sh" --arg approve "$HOOK_PATH/claude-approve.sh" '
    .hooks.Stop = ((.hooks.Stop // []) + [{"matcher": "", "hooks": [{"type": "command", "command": $stop}]}]) |
    .hooks.PreToolUse = ((.hooks.PreToolUse // []) + [{"matcher": "Bash", "hooks": [{"type": "command", "command": $approve}]}])
  ' "$SETTINGS" > "$SETTINGS.tmp" && mv "$SETTINGS.tmp" "$SETTINGS"
  echo "Lloyd Pager 3000: ON"
fi
