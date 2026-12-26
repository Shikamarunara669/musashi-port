#!/bin/bash
# Port agent: stays open and runs every job dropped into console/.do_script (a script name relative to console/),
# so builds and test runs start without touching Finder. Jobs run in the background; a new job may restart the
# game. Close this window to stop the agent. Log: console/agent.log
C="$HOME/Musashi Port/console"
caffeinate -dims -w $$ &
if [ -f "$C/.agent_pid" ] && kill -0 "$(cat "$C/.agent_pid")" 2>/dev/null; then echo "Agent already running."; exit 0; fi
echo $$ > "$C/.agent_pid"
echo "Musashi port agent running (pid $$). Leave this window open."
while true; do
  if [ -f "$C/.do_script" ]; then
    job="$(cat "$C/.do_script")"; mv "$C/.do_script" "$C/.do_script.done"
    echo "$(date '+%F %T') start $job" | tee -a "$C/agent.log"
    ( bash "$C/$job"; echo "$(date '+%F %T') end $job exit=$?" >> "$C/agent.log" ) &
  fi
  date +%s > "$C/.agent_alive"
  sleep 2
done
