# RuijieCampusAuth 接口参考

本文件记录三套实现实际提供的命令行接口、学校档案 schema 与数据文件格式。参数名取自源码（`RuijieCampusAuth.Cli/Program.cs`、`openwrt/ruijie-auth/cmd/ruijie-auth/main.go`、`python/src/ruijie_auth/cli.py`）。

---

## 1. C# CLI

程序集：`RuijieCampusAuth.Cli`。命令取第一个不以 `--` 开头的参数，省略时默认 `auth`。

### 1.1 用法

```text
RuijieCampusAuth.Cli <command> [options]

命令:
  status                         查看服务状态
  auth                           用当前设置执行一次认证
  service install|uninstall|start|stop|status
                                 管理 Windows 服务
  config init|show|path|takeover on|off
                                 管理 service.json
  profile list|show|import       管理学校配置档案
  debug list|status|run|stop|enable|disable|settings
                                 调试功能
  --list-devices                 列出 Npcap 网卡
```

### 1.2 全局选项

| 选项 | 说明 |
| --- | --- |
| `--interface <name>` | 网卡名称/描述/NPF 设备名 |
| `--username <user>` | 账号 |
| `--password <pass>` | 密码 |
| `--service-name <name>` | 私有尾 0x39 服务名 |
| `--static-id <id>` | 私有尾 0x54 静态 ID |
| `--server <mac>` | 锁定认证服务器 MAC |
| `--start-timeout <s>` | 启动等待秒数，默认 3 |
| `--timeout <s>` | 单次认证超时，默认 20 |
| `--retries <n>` | 重试次数，默认 4 |
| `--repeats <n>` | 重复轮数，默认 3 |
| `--list-devices` | 列出网卡后退出 |
| `--verbose` | 详细输出 |

认证成功输出 `RESULT SUCCESS` 并返回 0；失败输出 `RESULT FAILURE` 并返回 1。

### 1.3 `config`

| 子命令 | 参数 | 行为 |
| --- | --- | --- |
| `init` | `--username`、`--password`、`--interface`，可选 `--service-name`、`--static-id`、`--timeout`、`--retries`、`--repeats`、`--start-timeout`、`--check-interval`、`--retry-interval`、`--url`、`--server`、`--no-preempt` | 写入 `service.json` |
| `show` | 无 | 打印用户名、网卡、服务名、静态 ID |
| `path` | 无 | 打印 `service.json` 路径 |
| `takeover` | `on` / `off` | 设置客户端接管 |

`ServiceSettings` 默认值：`Timeout=20`、`Retries=4`、`Repeats=3`、`StartTimeout=3`、`Preempt=true`、`CheckInterval=2`、`RetryInterval=3`、`ConnectivityUrl=http://www.baidu.com/`。

### 1.4 `service`

| 子命令 | 行为 |
| --- | --- |
| `install` | 写入并启动服务（Linux 写入 systemd unit 并提示 `systemctl daemon-reload`） |
| `uninstall` | 卸载服务 |
| `start` / `stop` | 启停服务 |
| `status` | 打印安装/运行状态与 `service_status.json` |

### 1.5 `profile`

| 子命令 | 参数 | 行为 |
| --- | --- | --- |
| `list` | 可选 `--dir` | 列出档案路径 |
| `show` | `<profile.json>` 或 `--path` | 以 snake_case JSON 打印档案 |
| `import` | `<profile.json>`，可选 `--root` | 导入并备份 `settings.json` |

导入输出包含 `profile`、`settings`、`backup`、`applied` 四项。

### 1.6 `debug`

| 子命令 | 说明 |
| --- | --- |
| `list` | 列出调试功能、阶段、开关与状态 |
| `status <feature>` | 查询单个功能 |
| `run <feature> [--args '<json>']` | 执行功能 |
| `stop <feature>` | 停止功能 |
| `enable <feature\|all>` / `disable ...` | 开关调试功能 |
| `settings` | 打印调试设置（snake_case JSON） |

调试功能通过命名管道 `RuijieCampusAuth-Debug` 与服务通信。

---

## 2. OpenWrt CLI

二进制：`ruijie-auth`。无参数时打印用法并返回 2。

### 2.1 命令

| 命令 | 说明 |
| --- | --- |
| `version` | 打印版本、commit、Go 与平台 |
| `status` | 运行状态 |
| `log` | 查看日志 |
| `probe` | 网络探测；可选 `--device <egress>` |
| `tail` | 跟踪日志 |
| `selftest` | 自检 |
| `daemon` | 运行守护进程（procd 调用） |
| `auth` / `logoff` / `pause` / `resume` / `reload` | 控制运行中的守护进程 |
| `accounts` | 账号池（`list/lock/unlock/remove/rename/show` 等） |
| `servers` | 认证服务器列表 |
| `discovery` | 网卡/服务器发现 |
| `mac` | MAC 相关操作 |
| `interfaces` | 网卡列表 |
| `profile` | 档案（`list/show/import`） |
| `help` / `-h` / `--help` | 用法 |

### 2.2 路径

| 路径 | 说明 |
| --- | --- |
| `/etc/config/ruijie-auth` | UCI 配置与账号（conffile） |
| `/etc/ruijie-auth/profiles/` | 档案目录 |
| `/etc/ruijie-auth/servers.json` | 学习到的服务器 |
| `/var/run/ruijie-auth/status.json` | 运行状态 |

档案搜索路径：`/etc/ruijie-auth/profiles:/usr/share/ruijie-auth/profiles`。

---

## 3. Python CLI

入口：`ruijie-auth`、`ruijie-auth-menu`、`python -m ruijie_auth`。无参数进入数字菜单，有参数使用 argparse。

### 3.1 选项

| 选项 | 说明 |
| --- | --- |
| `-i, --interface` | 网卡名称、描述或 NPF 设备名 |
| `--list-interfaces` | 列出网卡后退出 |
| `-u, --username` | 校园网用户名；省略时交互输入 |
| `-p, --password` | 校园网密码；省略时隐藏输入 |
| `--timeout` | 超时秒数，默认 30 |
| `--retries` | 重试次数，默认 3 |
| `--log-file` | 日志路径，默认 `ruijie-auth.log` |
| `--logoff` | 仅注销当前 802.1X 会话 |
| `-v, --verbose` | 详细日志 |

### 3.2 协议常量（源码）

| 常量 | 值 |
| --- | --- |
| `RUIJIE_GROUP` | `01:d0:f8:00:00:03` |
| `STANDARD_GROUP` | `01:80:c2:00:00:03` |
| `RUIJIE_VENDOR_MARKER` | `00 00 13 11` |
| EtherType | `0x888e` |

---

## 4. 学校档案 schema

`SchoolProfile`（C# `RuijieCampusAuth.Core.SchoolProfile`，Python 与 Go 使用同名字段）：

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

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `name` | string | 显示名 |
| `school_code` | string | 锐捷学校代码 |
| `auth_mode` | string | `EAPMD5` / `PEAP` / `EAPTLS` |
| `service_name` | string | 私有尾 0x39 |
| `static_id` | string | 私有尾 0x54 |
| `self_service_url` | string | 自助服务 |
| `update_url` | string | 升级检查 |
| `portal_url` | string | Portal |
| `sam_host` / `sam_port` | string / int | SAM 直连心跳 |
| `dhcp_mode` | string | `none` / `before` 等 |
| `dhcp_timeout` | double | DHCP 超时 |
| `dhcp_option82` | bool | 是否使用 Option 82 |
| `ad_domain` / `ad_timeout` | string / double | AD 域 |
| `engine_version` | string | 引擎版本 |
| `notes` | string | 备注 |
| `extra` | object? | 扩展字段 |

导入只覆盖档案中非空/已声明的字段，保留账号与未知配置。

---

## 5. C# 数据文件

| 文件 | 格式 | 说明 |
| --- | --- | --- |
| `accounts.json` | JSON | 账号；密码字段为 `dpapi:` / `machine-dpapi:` / `plain:` 前缀 |
| `settings.json` | JSON | 设置与档案；字段 snake_case |
| `service.json` | JSON | `ServiceConfig`：`username`、`password`、`settings` |
| `discovery.json` | JSON | 网卡/服务器发现缓存 |
| `servers.json` | JSON | 学习到的服务器 |
| `service_status.json` | JSON | `ServiceStatus` |
| `takeover_state.json` / `takeover.ini` | JSON / INI | 接管状态与心跳 |
| `logs/` | 文本 | 服务、GUI、调试日志 |

`service.json` 的 `settings` 对应 `ServiceSettings` 类，字段包括 `interface`、`service_name`、`static_id`、`timeout`、`retries`、`repeats`、`start_timeout`、`preempt`、`check_interval`、`retry_interval`、`connectivity_url`、`server_lock`、`locked_server`、`takeover_enabled`、`dhcp_mode`、`dhcp_timeout`、`dhcp_option82`、`school_code`、`profile_name`、`auth_mode`、`self_service_url`、`update_url`、`portal_url`、`sam_host`、`sam_port`、`ad_domain`、`ad_timeout`、`engine_version`、`use_server_reauth`、`heartbeat`、`heartbeat_interval`、`guardian_enabled`、`guardian_url`、`guardian_interval`、`guardian_failures`。
