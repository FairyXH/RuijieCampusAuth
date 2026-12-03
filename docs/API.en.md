# RuijieCampusAuth Interface Reference

This document records the command-line interfaces, school-profile schema and data-file formats actually provided by the three implementations. Names come from the source (`RuijieCampusAuth.Cli/Program.cs`, `openwrt/ruijie-auth/cmd/ruijie-auth/main.go`, `python/src/ruijie_auth/cli.py`).

---

## 1. C# CLI

Assembly: `RuijieCampusAuth.Cli`. The command is the first argument not starting with `--`; it defaults to `auth`.

### 1.1 Usage

```text
RuijieCampusAuth.Cli <command> [options]

Commands:
  status                         Show service status
  auth                           Run one authentication with current settings
  service install|uninstall|start|stop|status
                                 Manage the Windows service
  config init|show|path|takeover on|off
                                 Manage service.json
  profile list|show|import       Manage school profiles
  debug list|status|run|stop|enable|disable|settings
                                 Debug features
  --list-devices                 List Npcap interfaces
```

### 1.2 Global options

| Option | Notes |
| --- | --- |
| `--interface <name>` | NIC name/description/NPF device |
| `--username <user>` | Account |
| `--password <pass>` | Password |
| `--service-name <name>` | Private tail `0x39` service name |
| `--static-id <id>` | Private tail `0x54` static ID |
| `--server <mac>` | Lock the authentication server MAC |
| `--start-timeout <s>` | Startup wait seconds, default 3 |
| `--timeout <s>` | Per-auth timeout, default 20 |
| `--retries <n>` | Retry count, default 4 |
| `--repeats <n>` | Repeat rounds, default 3 |
| `--list-devices` | List NICs and exit |
| `--verbose` | Verbose output |

Success prints `RESULT SUCCESS` and exits 0; failure prints `RESULT FAILURE` and exits 1.

### 1.3 `config`

| Subcommand | Options | Behavior |
| --- | --- | --- |
| `init` | `--username`, `--password`, `--interface`; optional `--service-name`, `--static-id`, `--timeout`, `--retries`, `--repeats`, `--start-timeout`, `--check-interval`, `--retry-interval`, `--url`, `--server`, `--no-preempt` | Write `service.json` |
| `show` | none | Print username, interface, service name, static ID |
| `path` | none | Print the `service.json` path |
| `takeover` | `on` / `off` | Set client takeover |

`ServiceSettings` defaults: `Timeout=20`, `Retries=4`, `Repeats=3`, `StartTimeout=3`, `Preempt=true`, `CheckInterval=2`, `RetryInterval=3`, `ConnectivityUrl=http://www.baidu.com/`.

### 1.4 `service`

| Subcommand | Behavior |
| --- | --- |
| `install` | Write and start the service (on Linux writes a systemd unit and prints `systemctl daemon-reload`) |
| `uninstall` | Uninstall |
| `start` / `stop` | Start/stop |
| `status` | Print install/run state and `service_status.json` |

### 1.5 `profile`

| Subcommand | Options | Behavior |
| --- | --- | --- |
| `list` | optional `--dir` | List profile paths |
| `show` | `<profile.json>` or `--path` | Print the profile as snake_case JSON |
| `import` | `<profile.json>`, optional `--root` | Import and back up `settings.json` |

Import prints `profile`, `settings`, `backup` and `applied`.

### 1.6 `debug`

| Subcommand | Notes |
| --- | --- |
| `list` | List debug features, phase, switch and state |
| `status <feature>` | Query one feature |
| `run <feature> [--args '<json>']` | Run a feature |
| `stop <feature>` | Stop a feature |
| `enable <feature\|all>` / `disable ...` | Toggle debug features |
| `settings` | Print debug settings (snake_case JSON) |

Debug features communicate with the service over the named pipe `RuijieCampusAuth-Debug`.

---

## 2. OpenWrt CLI

Binary: `ruijie-auth`. With no arguments it prints usage and exits 2.

### 2.1 Commands

| Command | Notes |
| --- | --- |
| `version` | Print version, commit, Go and platform |
| `status` | Runtime status |
| `log` | View logs |
| `probe` | Network probe; optional `--device <egress>` |
| `tail` | Follow logs |
| `selftest` | Self-test |
| `daemon` | Run the daemon (invoked by procd) |
| `auth` / `logoff` / `pause` / `resume` / `reload` | Control the running daemon |
| `accounts` | Account pool (`list/lock/unlock/remove/rename/show`, etc.) |
| `servers` | Authentication server list |
| `discovery` | NIC/server discovery |
| `mac` | MAC operations |
| `interfaces` | NIC list |
| `profile` | Profiles (`list/show/import`) |
| `help` / `-h` / `--help` | Usage |

### 2.2 Paths

| Path | Notes |
| --- | --- |
| `/etc/config/ruijie-auth` | UCI config and accounts (conffile) |
| `/etc/ruijie-auth/profiles/` | Profile directory |
| `/etc/ruijie-auth/servers.json` | Learned servers |
| `/var/run/ruijie-auth/status.json` | Runtime status |

Profile search path: `/etc/ruijie-auth/profiles:/usr/share/ruijie-auth/profiles`.

---

## 3. Python CLI

Entry points: `ruijie-auth`, `ruijie-auth-menu`, `python -m ruijie_auth`. No arguments opens the numeric menu; arguments use argparse.

### 3.1 Options

| Option | Notes |
| --- | --- |
| `-i, --interface` | NIC name, description or NPF device |
| `--list-interfaces` | List NICs and exit |
| `-u, --username` | Campus username; prompted when omitted |
| `-p, --password` | Campus password; hidden prompt when omitted |
| `--timeout` | Timeout seconds, default 30 |
| `--retries` | Retry count, default 3 |
| `--log-file` | Log path, default `ruijie-auth.log` |
| `--logoff` | Only log off the current 802.1X session |
| `-v, --verbose` | Verbose logging |

### 3.2 Protocol constants (source)

| Constant | Value |
| --- | --- |
| `RUIJIE_GROUP` | `01:d0:f8:00:00:03` |
| `STANDARD_GROUP` | `01:80:c2:00:00:03` |
| `RUIJIE_VENDOR_MARKER` | `00 00 13 11` |
| EtherType | `0x888e` |

---

## 4. School profile schema

`SchoolProfile` (C# `RuijieCampusAuth.Core.SchoolProfile`; Python and Go use the same field names):

```json
{
  "name": "<SCHOOL_NAME>",
  "school_code": "<YOUR_SCHOOL_CODE>",
  "auth_mode": "EAPMD5",
  "service_name": "<YOUR_SERVICE_NAME>",
  "static_id": "<YOUR_STATIC_ID>",
  "self_service_url": "<YOUR_SELF_SERVICE_URL>",
  "update_url": "<YOUR_UPDATE_URL>",
  "portal_url": "<YOUR_PORTAL_URL>",
  "sam_host": "<YOUR_SAM_HOST>",
  "sam_port": 0,
  "dhcp_mode": "none",
  "dhcp_timeout": 30,
  "dhcp_option82": false,
  "ad_domain": "<YOUR_AD_DOMAIN>",
  "ad_timeout": 120,
  "engine_version": "",
  "notes": "",
  "extra": null
}
```

| Field | Type | Notes |
| --- | --- | --- |
| `name` | string | Display name |
| `school_code` | string | Ruijie school code |
| `auth_mode` | string | `EAPMD5` / `PEAP` / `EAPTLS` |
| `service_name` | string | Private tail `0x39` |
| `static_id` | string | Private tail `0x54` |
| `self_service_url` | string | Self-service |
| `update_url` | string | Upgrade check |
| `portal_url` | string | Portal |
| `sam_host` / `sam_port` | string / int | SAM direct heartbeat |
| `dhcp_mode` | string | `none` / `before`, etc. |
| `dhcp_timeout` | double | DHCP timeout |
| `dhcp_option82` | bool | Use Option 82 |
| `ad_domain` / `ad_timeout` | string / double | AD domain |
| `engine_version` | string | Engine version |
| `notes` | string | Notes |
| `extra` | object? | Extension fields |

Import only overwrites declared/non-empty fields, preserving accounts and unknown settings.

---

## 5. C# data files

| File | Format | Notes |
| --- | --- | --- |
| `accounts.json` | JSON | Accounts; password fields use `dpapi:` / `machine-dpapi:` / `plain:` prefixes |
| `settings.json` | JSON | Settings and profiles; snake_case fields |
| `service.json` | JSON | `ServiceConfig`: `username`, `password`, `settings` |
| `discovery.json` | JSON | NIC/server discovery cache |
| `servers.json` | JSON | Learned servers |
| `service_status.json` | JSON | `ServiceStatus` |
| `takeover_state.json` / `takeover.ini` | JSON / INI | Takeover state and heartbeat |
| `logs/` | text | Service, GUI and debug logs |

The `settings` object in `service.json` maps to `ServiceSettings`, including `interface`, `service_name`, `static_id`, `timeout`, `retries`, `repeats`, `start_timeout`, `preempt`, `check_interval`, `retry_interval`, `connectivity_url`, `server_lock`, `locked_server`, `takeover_enabled`, `dhcp_mode`, `dhcp_timeout`, `dhcp_option82`, `school_code`, `profile_name`, `auth_mode`, `self_service_url`, `update_url`, `portal_url`, `sam_host`, `sam_port`, `ad_domain`, `ad_timeout`, `engine_version`, `use_server_reauth`, `heartbeat`, `heartbeat_interval`, `guardian_enabled`, `guardian_url`, `guardian_interval`, `guardian_failures`.
