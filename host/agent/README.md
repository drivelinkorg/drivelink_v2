# drivelink-agent

Linux service for sharing device links with authenticated TCP clients. The
[agent protocol](../../docs/protocol/agent.md) defines client-visible routing
and lease semantics. The [agent rules](CLAUDE.md) cover thread ownership,
shutdown ordering and the emergency path.

## Device ownership

- Each configured device has its own session, group mappings, control lease,
  clock model and recent event history.
- A device that loses its port goes offline and retries independently.
- Running the agent as a service keeps those sessions available when a ROS
  client exits or restarts.

## Source map

| Change | Owner |
|---|---|
| CLI flags, version, JSON settings and token loading | [Entry point](src/main.cpp), [version helper](src/version.hpp), [configuration parser](src/config.cpp) |
| Device opening, request forwarding and connection shutdown | [Agent runtime](src/agent.cpp) |
| Access policy, virtual slots and LIST synthesis | [Group routing](src/groups.cpp) |
| Lease transitions | [Lease state machine](src/lease.cpp) |
| How many requests a device gets at a time and whose is next | [Request pacing](src/pacer.hpp) |
| The device a Hello names, by alias or ID | [Device lookup](src/lookup.cpp) |
| Recent device events and arm state | [History](src/history.cpp) |
| Local serial enumeration and network discovery | [Port discovery](src/ports.cpp), [mDNS responder](src/mdns.cpp) |
| Installed service, device rules and package lifecycle | [Deployment files](deploy/) |

## Development run

Build the `drivelink-agent` target with the headless Linux superbuild
([host build](../README.md#build)). Run it in the foreground against a local
[vdev](../vdev/README.md) with a development token file:

```sh
drivelink-agent --token-file ./agent-token --device test=tcp://127.0.0.1:8765
```

- `READY tcp://127.0.0.1:47620` indicates that the listener is up. Device opens
  happen in the background and failures retry at the configured interval. Use
  the [CLI](../cli/README.md#through-an-agent)'s device list to confirm a device
  is online.
- Logs go to stderr.
- SIGINT or SIGTERM closes client sessions and sends DISARM to every online
  device at once. The agent exits when they have answered, or after 10 s
  whatever the request timeout is; a refused or unanswered DISARM is logged. A
  device still opening gets the same 10 s, then its open is cancelled (a
  `tcp://` endpoint that does not accept the connection can hold the exit for
  its request timeout).

## Configuration

`--config PATH` loads JSON ([shipped config](deploy/agent.json)); CLI flags
override file settings. The [parser](src/config.cpp) defines the accepted keys,
validation and precedence. The user-facing list is the
[configuration reference](https://drivelinkorg.github.io/drivelink_v2/reference/agent/).

- **Token.** A relative `token_file` resolves from the configuration file's
  directory and uses its first line. It is read only when neither `--token` nor
  `--token-file` replaces it, so a flag also recovers from a missing file.
- **Devices.** An empty list supports lobby queries. The agent rejects a
  configured list that cannot fit one ListDevices response.
- **Baud.** Serial devices default to `"baud": "auto"` (also emitted by
  `--list-ports`), or accept a fixed rate (`9600`–`4000000`).
- **Reconnect.** On reconnect to the same `device_id`, the agent keeps the
  detected rate as its hint and confirms an active serial link trial
  automatically. A first connect to an unknown device leaves any active trial
  for a client (`LINK_CONFIRM`, exclusive).

## Installed service

See [operator installation](https://drivelinkorg.github.io/drivelink_v2/pi/agent/)
and the [systemd unit](deploy/drivelink-agent.service).

- Check `journalctl -u drivelink-agent` for config and device-open failures.
- Exit status 2 indicates a config error and suppresses automatic restart.
- **An upgrade doesn't restart it,** because that disarms every device. Ubuntu's needrestart would do so by itself after any installation, so the
  package excepts the service ([needrestart.conf](deploy/needrestart.conf)). The new version runs after `sudo systemctl restart drivelink-agent`.
- A LAN listener can still serve TCP if binding the mDNS socket fails. Inspect
  discovery and connectivity independently.

## Tests

- Run `python tools/validate.py --only agent` from the repository root for Linux
  unit and vdev integration tests. On Windows this check uses WSL. Both tests
  carry the `agent` CTest label ([registration](CMakeLists.txt),
  [integration harness](test/agent_integration.py)).
- The package checks exercise staged and installed service behavior
  ([validation matrix](../../docs/development.md#validation-toolsvalidatepy)).
- The bench deployment check, `host/test/deploy_check.py`, requires systemd and
  a device ([bench instructions](../../docs/bench.md)).
