# 通用化与配置档案

> 目标：把项目从“某学校定制客户端”改造成“通用锐捷校园网开放认证器”。
> 产品本身不内置任何学校配置；学校差异全部放在 `profiles/` 的 JSON 档案里。

## 1. 产品定位

- 名称统一为“锐捷认证器 / 锐捷校园网开放认证器”。
- 支持官方协议（EAPOL / EAP-MD5，后续 PEAP/TLS/Portal/SAM），不依赖官方进程。
- 默认不写死学校代码、服务名、静态 ID、自助服务地址。
- 学校适配 = 导入一个 profile；协议层按 `auth_mode` 选择实现。

## 2. 配置档案

| 位置 | 用途 |
|---|---|
| `profiles/*.json` | 学校档案，随仓库分发，不编进二进制 |
| `profiles/<学校>.json` | 正式档案（已核对，可直接导入） |
| `profiles/README.md` | 字段说明与导入方法 |

导入命令：

```bash
dotnet RuijieCampusAuth.Cli.dll profile show "profiles/<学校>.json"
dotnet RuijieCampusAuth.Cli.dll profile import "profiles/<学校>.json"
dotnet RuijieCampusAuth.Cli.dll profile import "profiles/<学校>.json" --root "<安装目录>"
```

导入语义：

- 只覆盖档案中非空的字段；账号、密码、网卡、接管、Guardian 开关不动。
- 导入前备份 `settings.json.bak-<时间戳>`。
- 同时把自助/升级/Portal 地址写入 `debug.endpoints`，供调试页使用。
- `profile_name`、`auth_mode`、`school_code`、`service_name`、`static_id`、
  `dhcp_*`、`ad_*`、`engine_version` 会写入 `settings.json`，服务与 GUI 共用。

## 3. 本次已完成的通用化（C#）

| 项 | 之前 | 现在 |
|---|---|---|
| GUI 标题/托盘 | 含学校缩写 | `锐捷认证器` |
| 服务名 | 旧命名（含学校缩写） | `RuijieCampusAuth`（安装时移除旧服务） |
| Linux unit | 旧 unit 名 | `ruijie-campus-auth.service` |
| IFEO 标记名 | 旧标记名 | `RuijieTakeover`（恢复时兼容旧标记） |
| 调试管道 | 旧管道名 | `RuijieCampusAuth-Debug` |
| GUI 互斥锁 | 旧互斥锁名 | `RuijieCampusAuth-GUI` |
| 默认服务名 | `<service-name>` | 空，必须由 profile 提供 |
| 默认静态 ID | `<static-id>` | 空，必须由 profile 提供 |
| 快捷方式 | `RuijieCampusAuth.lnk` | `RuijieAuth.lnk` |

兼容说明：

- 旧服务名、旧 IFEO 标记名只保留在迁移代码里，不再作为产品标识。
- 已部署环境需要重新执行 `service install` 才会切换到新服务名；旧服务会在安装时被删除。
- 外部计划任务/VBS 名称不属于 C# 代码，迁移步骤见第 5 节。

## 4. 尚未通用化的部分（明确延期）

### Python 实现（`python/`）

- 发行名统一为 `ruijie-campus-auth`，导入名统一为 `ruijie_auth`；
  历史兼容别名已移除。
- 服务名与环境变量统一为 `RuijieCampusAuth` / `RUIJIE_SERVICE_DIR`。
- 学校差异读取同一套 `profiles/*.json`，不再内置学校默认值。

### OpenWrt 插件（`openwrt/`）

已完成（2026-11-20）：

1. 包名/目录：`ruijie-auth`、`luci-app-ruijie-auth`，配置
   `/etc/config/ruijie-auth`，零学校缩写。
2. 默认配置不含学校代码/服务名/静态 ID；`auth_mode` 默认 EAPMD5。
3. 学校档案走 `profiles/*.json`，与 C# 同一 schema；LuCI 可上传/粘贴，
   CLI 为 `ruijie-auth profile import`。
4. 算法层逐函数移植（私有尾、CRC、混淆、凭据加密、私有属性、RC4、
   MSCHAPv2、PEAP/EAP-TLS），测试向量与 C# 共用。
5. 认证器纯用户态、零 kmod；固件按需包含 UA3F/NFQUEUE、
   https-dns-proxy 与相应 kmod。两者边界不要混淆：ipk 保持可移植，
   固件承载整机防检测能力。
6. 构建脚本改名并加入 `.po → .lmo` 编译；ipk/固件均已验证可构建。

## 5. 部署迁移（现有 Windows 安装）

1. 停止旧 GUI 与服务。
2. 部署新二进制（D 盘目录可保持 `RuijieCampusAuth`）。
3. 执行 `RuijieCampusAuth.Cli.exe profile import "profiles/<学校>.json" --root <安装目录>`。
4. 执行 `service install`：安装 `RuijieCampusAuth` 并删除旧版本服务（旧名含学校缩写）。
5. 更新计划任务/VBS 名称时，保留旧名称作为一次性迁移来源，确认新任务可用后再删除。
6. 重启 GUI，确认标题、托盘、服务状态与认证均正常。

## 6. 固件通用性红线（2026-12-07）

> 与 `docs/FIRMWARE_PLUGIN_POLICY.md` 并列的第二条红线：前者管“哪些插件
> 能进固件”，本节管“哪些配置能进固件”。

### 6.1 红线

**通用固件里不得出现任何只对某一台设备、某一个学校、某一条线路成立的
内容。** 这类内容属于部署定制，只能落在设备运行时，不得写进
`openwrt/files/**`、`openwrt/scripts/**` 或任何随镜像分发的包。

判定口径：把它装到另一台同型号路由器、换一张 SIM/换一条宽带上，
它是否立刻变成错误或攻击面。是，则属于部署专用。

### 6.2 禁止进固件的内容

| 类别 | 示例（本项目实际出现过） |
|---|---|
| 学校/单位标识 | 学校代码、服务名、静态 ID、`profile_name`、校名 |
| 账号与凭据 | 学号、密码、token、证书、ZeroTier 节点密钥 |
| 网络身份 | 特定 SSID、BSSID、MAC、固定 IP/网段/网关 |
| 个人服务端点 | 个人化 DoH 地址、个人 FRP/natfrp 隧道、私人域名 |
| 单机脚本 | 针对某台上行/某块网卡的守护脚本（如 STA 保活轮询） |
| 单机调参 | 针对某条线路的限速值、某个时段的静默窗口 |

允许进固件的是**机制**而不是**取值**：探测脚本、profile 导入流程、
LuCI 页面、空默认值。取值由首启探测或用户在设备上填写。

### 6.3 两条落地规则

1. **设备专用改动只改设备**。要长期保留时写进设备的
   `/etc/*.sh`、`/etc/config/*`，并用 `/lib/upgrade/keep.d/` 或
   `sysupgrade.conf` 保住；**不要顺手改仓库源码**——那会随下一次
   构建扩散到所有设备。
2. **镜像默认值必须是“中性空值”**。认证器 `enabled` 可以默认开
   （空账号池时待机不发包），但设备、学校、账号、上游 DNS 必须为空
   或 `auto`。

### 6.4 审计方法

构建前对固件树做一次静态检查，命中即阻断：

```sh
# 学校/单位标识
grep -rniE "HXXY|华厦|school_code|profile_name|S12016004" openwrt/files openwrt/scripts
# 硬编码网络身份（排除 0.0.0.0/255/127）
grep -rnE "\b(10|172|192)\.[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}\b" openwrt/files
grep -rnE "([0-9a-f]{2}:){5}[0-9a-f]{2}" openwrt/files
# 个人端点 / 被禁插件
grep -rniE "resolver_url|frp-ice|natfrp|zerotier" openwrt/files openwrt/scripts
```

构建后再核一次 rootfs 与 manifest（缓存 ipk 会掩盖源码改动）：

```sh
grep -c wwan-watchdog <manifest>          # 应为 0
ls <root-ramips>/etc/wwan-watchdog.sh     # 应不存在
```

**缓存陷阱**：镜像构建会复用 `build/ipk-c/*.ipk`。改动过 ipk 内容后
必须先删除缓存 ipk 再编，否则旧包会被烘进 rootfs（本项目曾因此把已
移除的 watchdog 带进一版镜像）。

### 6.5 已清理项（2026-12-07，commit `03eee2a`）

| 移除项 | 归属 |
|---|---|
| `wwan-watchdog`（脚本 + init + config） | 设备专用：STA 上行保活，改由该设备本地维护 |
| `https-dns-proxy` 的 `resolver_url` | 个人化 DoH 端点 |
| `zzz-zt-zone` | 被禁插件的 glue；`build-target.sh` 现直接拒绝 `zerotier` |
| 认证器学校字段 | 默认配置只留 `auth_mode`/`device=auto`，学校走 profile |

## 7. 验证

```bash
dotnet build RuijieCampusAuth.slnx -c Release
dotnet test RuijieCampusAuth.Core.Tests -c Release
dotnet test RuijieCampusAuth.Service.Tests -c Release
dotnet RuijieCampusAuth.Cli.dll profile show "profiles/<学校>.json"
dotnet RuijieCampusAuth.Cli.dll profile import "profiles/<学校>.json" --root <安装目录>
```

预期：导入后 `settings.json` 的 `profile_name` 为档案名，`service_name`/`static_id`
与原版客户端一致，现有账号与网卡配置不变。
