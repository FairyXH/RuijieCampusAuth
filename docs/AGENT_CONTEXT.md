# Agent Context

> 跨会话交接文档。描述项目当前状态、架构、验证结果与下一步，不记录完整对话历史。
> 最后更新：2026-11-26

## 0. 仓库位置

- 源码仓库：`D:\Files\Develop\Cross-Platform\RuijieCampusAuth`
- 迁移前的旧仓库路径已废弃，文档与工具中的旧路径引用已同步更新。
- 部署目录仍为 `D:\Storageredirect\Program\RuijieCampusAuth`；源码迁移不影响
  已安装的 Windows 服务。

## 1. 项目是什么

通用的锐捷校园网第三方认证客户端（“锐捷认证器 / 锐捷校园网开放认证器”）。
使用官方协议做兼容认证，不依赖官方进程；学校差异通过 `profiles/*.json` 导入。
软件本体不写死学校参数；仓库附带一份已核对的正式档案。

三套实现：

- **根目录 C# / .NET 10**：Core + CLI + Windows 服务/Linux systemd + Avalonia GUI。
- **`python/`**：完整协议转译 + 数字菜单 CLI，无 GUI；协议模块与 C# 一一
  对应，`pytest` 60 项通过。
- **`openwrt/`**：Go 守护进程 + LuCI（2026-11-20 完成移植，见
  `docs/OPENWRT_PORT.md`）。

Python 通用化仍延期；OpenWrt 已按 `docs/GENERICIZATION.md` 完成改名、
档案化与零 kmod 改造。

## 2. 仓库结构

```
RuijieCampusAuth.Core/       协议、私有尾、EAPOL、PEAP/TLS、配置、服务安装器
  Protocols/                 PrivateProperties, Rc4, MschapV2, EapTlsStream,
                             PeapSession, PcapEapTransport, DhcpControl,
                             PortalClient, HttpJsonClient, ClientCenterClient,
                             WlanProfileManager, SamUpgradeClients, PeapVendorSegments
  Diagnostics/               OuiDetect, NicInventory, ArpMonitor, NetworkProbe,
                             ProxyDetect, DoctorPipe
  Debug/                     DebugSettings, IDebugFeature, registry, audit,
                             gateway/pipe client, features
  SchoolProfile.cs           profile 模型、导入
  Supplicant.cs              EAP-MD5 状态机
  Eapol.cs                   帧与服务器消息
  PrivateTail.cs             私有尾、CRC、混淆、凭据加密
  UserStore.cs               accounts/settings/discovery/servers
  ServiceConfig.cs           service.json
  ServiceInstaller.cs        服务安装、版本切换、旧服务迁移
  TakeoverPolicy.cs          IFEO 接管/恢复
RuijieCampusAuth.Service/    AuthWorker, Guardian, Takeover, DebugPipeServer
RuijieCampusAuth.App/        Avalonia GUI：账号/认证/服务器/服务/设置/档案/调试
RuijieCampusAuth.Cli/        auth/config/service/debug/profile
RuijieCampusAuth.Core.Tests/ 65 tests
RuijieCampusAuth.App.Tests/  34 tests
RuijieCampusAuth.Service.Tests/ 管道集成测试（需先停止运行中的服务）
profiles/                    学校档案（每校一份 JSON）
tools/re_diff/               Unicorn 原版函数调用器
docs/                        上下文、逆向、适配、协议档案
openwrt/                     锐捷认证器 OpenWrt 版：ruijie-auth（Go）+ luci-app-ruijie-auth
  ipk/                       预编译插件镜像：<arch>/<package>/<version>/<file>.ipk
  firmware/                  预编译固件镜像：<target>/<subtarget>/<profile>/<version>/
python/                      完整协议转译 + 菜单 CLI（60 项测试，无 GUI）
```

## 3. 构建 / 测试

```bash
dotnet build RuijieCampusAuth.slnx -c Release
dotnet test RuijieCampusAuth.Core.Tests -c Release
dotnet test RuijieCampusAuth.Service.Tests -c Release
```

- SDK：.NET 10.0.302。
- 发布：`build-csharp.ps1 -Runtime win-x64`（framework-dependent）。
- 测试：Core 65 通过（含原版二进制差分向量）；App 34 通过；Python 60 通过。
- Service 管道测试会占用全局命名管道 `RuijieCampusAuth-Debug`。本机有
  运行中的 `RuijieCampusAuth.Service` 时，测试客户端会连到真实服务，
  `DebugPipeTests` 可能误报；跑该测试前先 `Stop-Service RuijieCampusAuth`。

## 4. 部署与数据目录

当前安装目录：`D:\Storageredirect\Program\RuijieCampusAuth`。

| 文件 | 用途 |
|---|---|
| `accounts.json` | 账号池（DPAPI） |
| `settings.json` | GUI/服务共用设置、profile、debug |
| `service.json` | 服务配置（LocalMachine DPAPI） |
| `discovery.json` | 网卡/服务器发现缓存 |
| `servers.json` | 学习到的认证服务器 |
| `service_status.json` | 服务状态 |
| `takeover_state.json` / `takeover.ini` | 接管状态/心跳 |
| `logs/service.log`、`logs/csharp-gui.log`、`logs/debug.log` | 日志 |

Windows 服务：

- 服务名：`RuijieCampusAuth`（显示名 `Ruijie Auth`）。
- 已部署服务与进程位于 `D:\Storageredirect\Program\RuijieCampusAuth`。
- LocalSystem，自动启动，`depend=npcap`，SCM 恢复 5s/10s/30s。
- Linux unit：`ruijie-campus-auth.service`。

Deep Freeze：

- 程序与数据放 D:；环境变量放用户级。
- 不要在冻结的 C: 上部署二进制/配置；C: 只保留冻结基线内容。
- C: 冻结基线：`C:\Program Files\restart_ruijie.vbs`（SHA256
  `D1833A456CAB97FA5EE2F652A92852AC8E5E392ED668B8A93AD6BFAEE77623EB`）、
  登录任务 `RunHXXYNet`、服务注册 `RuijieCampusAuth`。
- 服务镜像固定为
  `"d:\storageredirect\program\ruijiecampusauth\RuijieCampusAuth.Service.exe"`，
  `AUTO_START`/`LocalSystem`/`depend=npcap`，恢复 5s/10s/30s。
- 后续版本只能替换 D: 程序文件；不得改服务名、服务 exe 名、GUI exe 名、
  部署路径、`--tray --auto` 或 `--restore-client` 入口。VBS 同时识别
  `RuijieTakeover` 与旧 `HXXYTakeover`。

## 5. 配置档案（多学校）

- 目录：程序目录 `profiles/` 或当前目录 `profiles/`。
- CLI：`profile list|show|import [--root <安装目录>]`。
- GUI：`档案` 页选择后“导入/切换”。
- 导入只覆盖档案声明字段；账号、网卡、接管、Guardian 不变；自动备份
  `settings.json.bak-<时间戳>`。
- `profiles/` 可放多份 `<学校>.json`，导入只覆盖档案声明字段。
- 已入库档案：`厦门华厦学院.json`（实网核对）+ `厦门工学院.json` /
  `厦门理工学院.json` / `华南农业大学.json`（2026-11-20 从安装包逆向生成，
  method 与未还原项见 `docs/REVERSE_ENGINEERING.md` §3.1；三校 static_id、
  service_name 均需实网 0x54/0x39 属性确认）。注意：SCAU 安装包原文件名
  误标"闽南农业大学"，档案以客户端 OEM 标识华南农业大学（hnny）为准。
- OpenWrt 端用同一份档案：`ruijie-auth profile import --file "<学校>.json"`
  写入 `/etc/config/ruijie-auth`，或 LuCI「学校档案」页上传/粘贴。

档案字段与适配流程见 `profiles/README.md`、`docs/ADAPTATION.md`。

## 6. 功能状态

| 能力 | 状态 |
|---|---|
| EAP-MD5 有线认证 | 已实现并线上验证 |
| 私有尾/CRC/混淆/凭据加密 | 已实现，原版函数差分一致 |
| 服务器私有属性 TLV/RC4 | 已实现；SU_REAUTH_INTERV 驱动重认证 |
| DHCP（Windows API） | 已实现，status/renew/release/release-renew |
| 诊断（OUI/NIC/ARP/探测/代理/拨号/医生管道） | 已实现 |
| Portal eportal | 已实现，待现场 |
| 客户端中心/自助/服务列表/用户消息/Portal UDP | 已实现 |
| PEAP/MSCHAPv2/EAP-TLS | 已实现，待真实 RADIUS |
| 无线 WPA2-Enterprise | 已实现，待真实 AP |
| SAM | UDP/DES 探针，报文布局待抓包 |
| 升级 | GET 检查；下载/安装未实现 |
| 多档案 GUI/CLI 切换 | 已实现 |
| OpenWrt EAP-MD5 + 私有尾 | 已实现，go test + qemu selftest |
| OpenWrt 服务器私有属性 + RC4 | 已实现，真实抓包向量测试 |
| OpenWrt PEAP / EAP-TLS | 已实现，待真实 RADIUS |
| OpenWrt 学校档案导入 | 已实现（CLI + LuCI 上传） |
| OpenWrt LuCI 8 页 + zh-cn | 已实现，ipk 含 .lmo |
| password-change / config-update | 计划态（端点/字段无证据） |
| 小锐 WiFi 分享 | 计划态（驱动级） |

每个功能都有 `debug` 功能名，GUI「调试」页和 CLI `debug` 命令共用。

## 7. 已验证状态（2026-11-19 全量校对轮）

- **核心算法差分（Unicorn 直调原版二进制，全新随机向量）**：CRC16、
  字节混淆、私有头构建、MD5、凭据加密 —— 20/21 一致；唯一"不一致"是
  47 字节向量（原版要求 len%16==0 否则拒绝执行，C# 内部填充，调用契约
  差异而非算法差异）。
- **完整 569 字节私有尾**：本机真实抓包（live-auth.pcap，服务器接受并
  认证成功）的 Identity 与 MD5 Response 两份尾包，用 C# `BuildTail`
  以捕获的 nonce/fingerprint/MAC/IP/静态 ID/GB10 服务名输入重建，
  **569/569 字节逐字节一致**（两份）。`build/capture/tail-compare.json`。
- **服务器私有属性解析器重写**：原格式是分段结构（GBK 消息段 + 0x6F
  固定块 + 两个版本门 + 15 字节解混淆段 + `[1311][type][len=value+2]`
  TLV 循环），不是平铺 TLV。C# 重写后与原版 `ParsePrivateProperty`
  (0x537ee0) 在真实抓包字节上逐字段一致（消息、hash 0x19594C7A、
  interval 20000ms、全部 10 个 TLV、RC4 key/IV）。
  `build/capture/original-parse-truth.json`。
- **实测互证**：ENCRYPT_KEY=7C73533126403871 / ENCRYPT_IV=4163332331215164
  与 dircomm.log 的 SAM DES key/IV 一致（SAM 复用认证下发的 key/IV）；
  MSG_CLIENT_PORT=138、INDICATE_SERV_IP=<server-ip> 与 dircomm 一致。
- **GetDHCPAuthPhase 差分**：phase=3+首次+DHCP 激活 → `63 01 03`
  len 3，与 C# `DhcpPhase(3)` 一致；非首次 → len 0。
- **GetServiceName 差分**：空配置 → len 0（无段），与原版一致。
- 测试：Core 46/46（含真实抓包 554 字节锁定向量）、Service 1/1。

### OpenWrt 端口（2026-11-20）

- `go test ./...` 全通过（protocol/config/profile/supplicant/servers/network）；
  `go vet` 干净；`gofmt -l` 无输出。
- 私有尾 569 字节、真实抓包私有属性块（10 属性 / hash 0x19594C7A /
  interval 20000 / ENCRYPT_KEY+IV）、RC4、MD4、MSCHAPv2 RFC 向量、
  PEAP 分片布局全部有 Go 测试。
- **2026-11-20 认证链路复核**：用 `live-auth.pcap` 的三份真实尾包
  （EAPOL-Start、Identity、MD5 Response）做 Go `BuildTail` 逐字节向量，
  三份均 569/569 一致；Start 用会话 nonce + 全零指纹，Identity 用会话
  nonce + 随机指纹，MD5 用随机 nonce/指纹 + challenge 作 IV。
- 复核中修复：服务器应答后仍补发 EAPOL-Start；常驻会话重认证时
  `handled` 去重表未清空（成功和主动重认证两处）；服务器主动重认证
  缺少超时兜底（现已重置认证定时器，失联会返回超时）；TLS 桥接关闭与
  并发读写的 channel 竞争；2 字节私有属性按 signed 解码（C# 为
  unsigned）；PEAP TLS 版本窗口收窄到 1.0-1.2（排除 PEAP 不支持的 1.3）。
- amd64 原生与 mipsle（`qemu-mipsel`）`ruijie-auth selftest` 通过。
- ipk 重新构建：`ruijie-auth_0.2.0_mipsel_24kc.ipk` 2,299,694 字节，
  SHA256 `377e8d4e07470e11df84822aa828a3c729460ffc98ed928d8f283319a96a3fe1`。
- **2026-11-21 插件重打**：源码 main `9be8b58`，产物
  `ruijie-auth_0.9.0_mipsel_24kc.ipk` 2,299,758 字节，SHA256
  `8da2e94b34b345f5ff429565b1285304e50f5d003cd0ecc3de9898529e13b3d1`；
  8 个 LuCI 页面与源码 LF blob 逐一一致，zh-cn lmo 未变。已覆盖
  `dist/openwrt/` 与 R3G 工具包。
- **2026-11-21 最终整机固件**：源码 main `8f3d877`，sysupgrade
  14,808,186 字节，SHA256
  `75f3e71a520ad448006b3149b9907883d0bbdb42a5c1120182030bcbbb19f02d`；
  Breed 21,364,736 字节，SHA256
  `4d8a44d5cf998429288fd5e8105991f01a3174832ff03ea8ae02190734543160`；
  kernel1 未变 `f1718d09...`，rootfs0 12,976,128 字节 `778ef9b9...`。
  ipk 2,742,009 字节 `3a95271c...`（log/probe/full/logs2）。
  manifest 含 `luci-app-vantage`、`luci-i18n-vantage-zh-cn`、
  `luci-theme-vantage`、`https-dns-proxy`、`luci-app-https-dns-proxy`、
  `luci-i18n-https-dns-proxy-zh-cn`、防检测 kmod、iptables 模块、ipset、
  luci-compat；UA3F 3.7.0 通过 FILES 内置（`/usr/bin/ua3f`），
  `ruijie-disguise` 默认 `full`，UA3F S98 → disguise S99。DoH 使用自定义
  AdGuardHome 端点；外网探测为 TCP 53 四目标 + HTTP 204 回退。
- （历史，2026-11-20 构建）R3G 整机镜像：9,155,706 字节（8.7MiB），SHA256
  `91f3520ac8837f3a40530813de0c488e00c0edecb94e96efe26f97954d0e1e5f`；
  rootfs 含 `ruijie-auth` 包、8 个 LuCI 视图、`ruijie-auth.zh-cn.lmo`，
  已在 squashfs 内逐项核对。当前产物以本文件上方的最终构建为准。
- 产物整理到 `dist/openwrt/`（gitignored）：ipk、sysupgrade、Breed
  镜像、kernel1/rootfs0、manifest、mipsle/amd64 daemon、zh-cn lmo、
  `SHA256SUMS.txt`、`BUILD_INFO.txt`。刷机包
  `D:\Files\Develop\OpenWrt\MiR3G_V1-Openwrt` 已同步新镜像/新 ipk，
  删除旧 `ruijie-auth` ipk，并更新 checksums、README、刷写教程、自启示例
  和智能检测脚本（移除 DoH 守护）。
- `scripts/po2lmo.py` 生成的 `.lmo` 与 24.10 官方
  `https-dns-proxy.zh-cn.lmo` 逐键值一致（154/154）。
- **中文 i18n 100%**：185 个 JS `_()` 词条全部有译文（0 缺失、0 空、
  0 fuzzy）；`.po` 187 条编译为 182 条 LMO（5 条与 msgid 相同的协议名
  按 LuCI 规则省略）；x86_64 QEMU 运行时目录按 hash 逐条验证 8 个菜单
  标题和 8 个页面全部命中，含账号池/WAN 多选/自检三条长说明。CLI 的
  `selftest`、`status`、`interfaces`、`accounts` 与日志级别标签也已中文化。
- x86_64 OpenWrt QEMU 冒烟：`selftest` 通过；`interfaces` 将 br-lan 标为
  WAN；daemon 在 br-lan 上完成 Logoff→4×Start→paused；QEMU 演示档案
  `profile import` 写入 8 字段并生成 backup，reload 后状态显示 profile；
  LuCI 页面 200、`lang_zh-cn`、translations 端点全量中文命中。
- 仓库附带的正式档案已用 C# CLI 与 OpenWrt Go CLI 分别 `profile show`
  验证，并用 Go CLI 导入临时 UCI 配置，应用 13 个字段。

### R3G 无线解锁固件（2026-11-23）

- 需求：禁用 DFS、任意国家码下 2.4G/5G 全信道可用、发射功率解除监管
  上限。无线栈是 **backports-6.12.6**（`kmod-cfg80211`），不是内核树，
  所以只改 cfg80211，内核镜像不动。
- 补丁在 `D:\Files\Develop\OpenWrt\MiR3G_V1-Openwrt\source-patches\wireless-unlock\`：
  - `350`：`map_regdom_flags()` / `handle_channel()` 去掉 DFS / NO_IR 标志；
  - `351`：`cfg80211_chandef_dfs_required()` 恒 0；辅助函数标
    `__maybe_unused` 过 `-Werror`；
  - `352`：`freq_reg_info_regd()` 无规则时返回兜底
    `2402-2482@40`、`2474-2494@20`（ch14 802.11b）、`5150-5925@160`；
  - `353`：`chan->max_power` 恢复驱动 `orig_mpwr`（mt76 每信道 30 dBm），
    不再被国家码 max EIRP 压低；EEPROM/固件仍做硬件限幅。
- 构建环境：源码树在 Ubuntu 26.04 上直接 `make` 会因新 glibc/GCC 编不过
  老 host `m4 1.4.19` / `cpio 2.15`；改用官方 **SDK 24.10.0
  mt7621**（内核 6.6.73）编译 `kmod-cfg80211`。最终模块 `5c5bd4…`，
  vermagic `6.6.73 SMP mod_unload MIPS32_R2 32BIT`，
  `CONFIG_MODVERSIONS` 未开，`compat.ko` 与官方字节一致。
- 组镜像用 Image Builder + `EXTRA_FILES` 覆盖（包安装后覆盖
  `/lib/modules/6.6.73/cfg80211.ko`）；`build-image.sh` 新增
  `EXTRA_FILES` 可选覆盖层。全量镜像 507 包，kernel1 哈希仍为
  `f1718d09…`，证明内核未变。
- 固件使用正常命名（不再带 `_DFS` 后缀）。2026-11-23 0.11.4：
  `ruijie-auth 0.11.4`（commit `9f1c6ad-hb-off`，SAM 心跳默认关闭），
  内置官方 `zerotier 1.14.1-r3` + 本机 LuCI 页面（VPN → ZeroTier），
  sysupgrade `3f679b…`，Breed `40007c…`，rootfs0 `c2c737…`，认证器
  ipk `781d1b…`，kmod ipk `0a1016…`。旧固件与旧 0.10.0 ipk 在
  `MiR3G_V1-Openwrt\Backup\firmware-2026-11-21\`。
- 06:00 认证恢复成功，但 SAM 心跳目标 `172.22.11.1:53` 不可达
  （ping 100% loss、DNS 超时；公共 DNS 正常），心跳每 3 次无响应
  触发重认证，约每 1 分 36 秒循环一次。06:09 已 `heartbeat=0` 止损；
  0.11.4 把 Go/UCI/LuCI 默认全部改回关闭。仅当 SAM 可达时手动开启。
- ZeroTier：`/etc/config/zerotier` 是 conffile，sysupgrade 保留 secret/
  网络 ID/enabled；LuCI 页面由固件 FILES 内置（`www/.../zerotier/*.js`、
  menu/ACL/rpcd/lmo、`/etc/init.d/luci-zerotier`），daemon 由 opkg 管理。
- 非内置应用保留：`/etc/custom-packages/` 或
  `/mnt/*/custom-packages/` 放 ipk + install.sh；首启
  `99-custom-packages` 调 `/usr/sbin/custom-packages-restore`，
  `/lib/upgrade/keep.d/custom-packages` 保留缓存。natfrp 安装约 41MB，
  overlay 约 53MB，大包建议放 U 盘。
- 0.11.2 LuCI 补全：设置页新增“SAM 心跳”页签（开关 + 间隔）；Debug
  页新增 `probe`（可选出口设备）与 `tail` 私有尾生成器；学校档案页
  新增 `profile show` 的“查看”弹窗；PO 新增 20 条中文，LMO 9120 字节。
  CLI 里只剩 `daemon`/`help` 没有 UI，其余全部有入口。
- LuCI 静态资源 `?v=` 来自 `/usr/lib/opkg/status` 的 mtime。可复现镜像
  把它固定成 2025-02-03，升级后浏览器会继续用旧 view。2026-11-23
  01:32 已 `touch /usr/lib/opkg/status` 并清 `/tmp/luci-indexcache.*`，
  主页面 `luci.js?v` 变为 `...-1795368721`；新增
  `files/etc/uci-defaults/99-luci-cache-bust`，下次镜像首次启动自动
  刷新资源版本。
- 0.11.1 曾默认开启心跳；0.11.4 因 SAM `172.22.11.1` 不可达、
  每约 1 分 36 秒触发重认证循环，已改回默认关闭；仅当 SAM 可达时
  在设置页手动开启。
  构建时 VM 不是 git checkout，用 `git archive` 同步 `ruijie-auth` 和
  `files`，并做了 CRLF→LF 归一化。
- 2026-11-23 01:00 已刷 0.11.0 并验证；01:07 打开 `heartbeat=1`；
  01:24 刷到 0.11.2；01:52 刷到 0.11.3。06:00 认证成功，但 SAM
  `172.22.11.1:53` 不可达，心跳每 3 次无响应触发重认证，约每
  1 分 36 秒循环；06:09 `heartbeat=0` 止损；06:16 刷到 0.11.4
  （默认心跳关闭），认证成功、ZeroTier ONLINE <zerotier-ip>/24、
  无线 ch13/ch60 保持、overlay 46.8M 空闲。
- 非内置包恢复机制已就位：`/etc/custom-packages` 或
  `/mnt/*/custom-packages` + `install.sh`，首启
  `99-custom-packages` / 手动 `/usr/sbin/custom-packages-restore`；
  keep.d 保留缓存。SakuraFrp/雷神这次未装回，`/etc/config/natfrp`
  等配置仍保留；natfrp 安装约 41MB，和大包雷神一起放 overlay 不现实，
  建议 U 盘缓存。
- 2026-11-23 02:04 起稳定性监测：每 15 分钟（02:15–09:30 的
  :00/:15/:30/:45），日志 `logs/router-stability-2026-11-23.md`，
  最终报告 `docs/ROUTER_STABILITY_2026-11-23.md`；自动化
  `automation-87ecf198-7b77-441d-8aa5-43c33442c8f4`，09:30 出报告后暂停。
  重点看 06:00 认证恢复、SAM 心跳是否稳定、ZeroTier 是否上线。
- 最终报告已生成（`docs/ROUTER_STABILITY_2026-11-23.md`，覆盖到
  09:37）：认证稳定，ZeroTier ONLINE <zerotier-ip>/24，无线未变；
  SAM 心跳因目标不可达已默认关闭；09:03 一次 4 秒瞬时认证失败已自愈。
  监测任务已暂停。
- 实机调优（2026-11-23）：2.4G **ch13/HT20/26 dBm**（配置曾写 HT40，
  ch13 实际回落 20MHz，已把配置对齐 HT20）；5G **ch60/VHT80/23 dBm**，
  客户端协商 866 Mbps；ch165 VHT80 中心 171（5855）越界，客户端不吃
  80MHz；5G 空闲块 36/52/60 均可。
- 注意：这是非标准监管行为；实际 PA 输出仍受 EEPROM 限幅，ch14 只到
  802.11b。

### Wave 1 多机型构建（2026-11-23）

- 新构建链：`openwrt/scripts/build-target.sh` + `scripts/profiles/*.env` +
  `scripts/packages/{lite,standard}.txt`；`build-wave1.sh` 批量构建。
  产物直接写入 `openwrt/firmware/<target>/<subtarget>/<profile>/<version>/`。
- 15 个 mipsel profile 全部构建成功：lite/UA2F 7 个，standard/UA3F 8 个。
  结果表见 `docs/WAVE1_BUILD.md`。
- 关键尺寸：R4A V1 lite 10,880,098 字节（squashfs 7.46MB，186 包）；
  standard 15.0–15.6MB；hEX lite 9.96MB 最小。
- R4A profile 的 `IMAGE_SIZE` 是 **14,848KB**，教程里的 `0x800000`
  只是保守擦除范围；lite 可装，standard 约 15.5MB 超出。UA2F 是 16MB
  机型的正确工具，UA3F 需要 32MB+。
- 矩阵构建只复制通用 overlay（auth/disguise/hotplug/sysctl/cache-bust）；
  R3G 专用 `r3g-defaults`、`ua3f-scope`、mwan3、SQM、USB/IP、
  custom-packages 不再进入 lite/standard。
- 首启默认值在 `files/boards/common/etc/uci-defaults/zz-common-defaults`：
  device=wan、DoH 127.0.0.1:5053、UA2F/UA3F 自动选择、flow offloading 关闭。
- 全架构 ipk 已入库：`ruijie-auth` 33 个架构、UA3F 10 个、UA2F 9 个、
  DoH 36 个；`openwrt/scripts/build-arches.sh` 可重建。见
  `openwrt/ipk/README.md`。
- 待真机：R4A V1 优先（本地 Breed/备份/教程齐全），然后 K2P 或 C6 v3
  验证 lite，Newifi D2 或 AC2100 验证 standard。

### 真实校园网端到端（2026-11-20）

- **Ubuntu 桥接**：VMware 改为桥接后，Ubuntu `ens33`（`172.18.28.21/17`）
  作为真实 802.1X 客户端。Go 守护进程与最终 C# 0.9.1 tar 包分别完成
  EAP-MD5 认证，服务器 `<auth-server-mac>`，收到私有属性
  `INDICATE_PORT=53`、`INDICATE_SERV_IP=2887125761`、
  `MSG_CLIENT_PORT=138` 与欢迎消息；C# CLI 输出 `认证成功` /
  `RESULT SUCCESS`。
- **OpenWrt 桥接**：x86_64 QEMU 使用 `macvtap0`（挂在 `ens33`）获得
  `172.18.28.23/17`，`ruijie-auth 0.9.0` 在 `br-lan` 上完成真实
  EAP-MD5 认证；LuCI 登录 200，概览/账号/档案/设置四页均渲染，
  运行时中文目录 79,255 字节且包含“锐捷认证器”。
- **C# Linux 崩溃修复**：`struct pcap_pkthdr` 的 `timeval` 在 64 位
  Unix 为 16 字节，旧代码按 Windows 8 字节布局读取 `caplen`，导致
  `pcap-reader` 越界复制并崩溃。现按平台取偏移（Windows 8 / 64 位
  Unix 16 / 32 位 Unix 8），提交 `d45e671`。
- **账号单会话限制**：同一账号在 OpenWrt、Ubuntu、Windows 多端同时
  认证时，后认证端会顶掉先认证端；表现为“服务器未返回可读原因”。
  测试必须先在旧客户端执行 Logoff，或等待会话释放。
- **发布**：`v0.9.0` 已发布；因 Linux 包早于上述修复，补发
  `v0.9.1`（Windows/Linux 重新构建，OpenWrt ipk 代码未变，继续使用
  0.9.0 包）。`v0.9.1` 已设为 Latest，5 个资产全部上传，GitHub 记录的
  SHA256 与本地 `SHA256SUMS.txt` 一致；Ubuntu 应用菜单中的已安装版本
  已同步为 0.9.1。
- 仍未验证：真实 RADIUS 上的 PEAP/EAP-TLS。

### 2026-11-20 重启后网络管家误报离线

- 重启后 WLAN（`ZhangAndroid`）先取得默认路由：WLAN metric 10，校园网卡
  `NG-TMP-0000` metric 60。NetworkGuardian 的 Npcap 原始探测实际沿默认
  路由发包，导致源地址为 `172.18.28.6` 的探测从 WLAN 发出、收不到回应，
  校园网卡被判离线；服务因此每约 15 秒 DHCP + Logoff + 重认证。
- 用四个探测目标（223.5.5.5、119.29.29.29、180.76.76.76、
  114.114.114.114）的临时 `/32` 路由走校园网卡后，NetworkGuardian 立即
  恢复 `InternetVerified online 1/1`（TCP 1/4、ICMP 2/2），随后稳定为
  校园网卡 metric 10、WLAN 12；临时路由已删除。
- 结论：NetworkGuardian 配置未变；触发因素是默认出口/开机顺序，而不是
  认证服务或 VBS 注册。服务侧已加兜底：Guardian 报离线达到阈值时，用
  认证网卡源 IP 对 `connectivity_url` 做 TCP 复核（80/443），成功则保持
  会话，失败才重认证（提交 `8aad631`）。

### R3G 真机核验与备份（2026-11-21）

- 设备：小米路由器 3G 原版（R3G V1），MiWiFi 2.25.124，Linux 3.10.14，
  MT7621A / 253124 KiB RAM / ESMT 128MiB NAND（2048B page、64B OOB、
  HW ECC 4-bit），U-Boot 4.2.S.1，xHCI USB3；确为 V1，不是 4A/R3Gv2。
- 原厂分区编号与 OpenWrt 不同：`mtd0` 是 `ALL` 主设备，`mtd1` 才是
  Bootloader，`mtd4` 才是 factory；`mtd10/11/12` = rootfs0/rootfs1/
  overlay，总边界仍是 `0xA00000 + 0x7580000`。工具包的备份说明、刷写
  教程与 README 已按实测修正。
- factory MAC 实测：`0xE000` = LAN（gmac0），`0xE006` = WAN（gmac1）；
  旧文档标签写反，已修正。
- 兼容性：sysupgrade CONTROL 的 `BOARD=xiaomi_mi-router-3g` 与设备一致；
  Breed 镜像绝对偏移 `0x200000/0x600000/0xA00000` 与原厂 kernel0/
  kernel1/rootfs0 对齐；工具包 Breed 文件 SHA256 与预期一致
  （`05ebb31f...`），设备 mtd1 仍是原厂 bootloader。
- 备份：`D:\Files\Develop\OpenWrt\MiR3G_V1-Openwrt\Backup`，589MB；
  23 个分区 dump + OOB + 17 个文本快照 + Breed 全片 raw
  （`MiR3G_V1_编程器固件模板_raw.bin`，138,412,032 字节 = 128MB 数据
  + 4MB OOB，SHA256 `3c4532d4...`），43 项 SHA256 全通过。
  raw 布局为 4×[512 数据 + 16 OOB]；拆 OOB 后 kernel0/1、rootfs0、
  overlay、config..reserved0 与刷 Breed 前逐字节一致，rootfs1 仅 2 个
  单比特差异；OOB spare[0] 全 0xFF，无坏块标记。
- 风险：备份时 BaiduNetdisk 在运行并在目录内生成了
  `backup.log.baiduyun.uploading.cfg`，需确认该目录不在同步范围并检查
  云端副本；factory/MAC 不应上传。
- 2026-11-21 已把 Breed 写入原厂 Bootloader 分区（mtd1）：
  `mtd write /tmp/MiR3G_V1_Breed.bin Bootloader` 返回 0，回读前 137250
  字节 MD5 `e65d388129a6d1ac39abf99329f1978b` 与源文件一致，剩余部分
  全 0xFF，factory 分区 MD5 未变；随后已进入 Breed（192.168.1.1），
  并完成上条所述全片 raw 备份。
- **2026-11-21 刷入 OpenWrt**：Breed 1.2 的“小米 R3G 原厂 → 固件”
  不接受合并的 15MB Breed 镜像（预处理失败）；实测有效的路径是
  “常规固件 → 闪存布局 小米 R3G OpenWrt”，分别上传 kernel1 与
  rootfs0。落点经刷后 raw 备份逐区确认：kernel1 → `0x600000`，
  rootfs0 → `0xA00000`，kernel0（`0x200000`）保留原厂，bootloader /
  factory / overlay 未动。工具包已补入 kernel1/rootfs0 两个分区文件。
- Breed 环境变量 `autoboot.command = boot flash 0x600000` 已写入，
  41 个原字段（MAC/SN/WiFi 等）全部保留。
- 重启后 OpenWrt 24.10.0 正常启动：board `xiaomi,mi-router-3g`，
  kernel 6.6.73，rootfs squashfs。`ruijie-auth 0.9.0` 守护进程运行，
  设备端 `selftest` 全通过；8 个 LuCI 页面 HTTP 200 且哈希与源码一致；
  中文目录含“锐捷认证器”。刷入时尚未配置账号，WAN 未插线。
- MAC 映射注意：原厂 0xE000=LAN、0xE006=WAN；OpenWrt 24.10 相反
  （wan=0xE000 的 ...33，br-lan=0xE006 的 ...34）。
- 2026-11-21 LAN 已改为 `10.0.0.1/24`（原 `192.168.1.1`）；DHCP 池保持
  `100–249 / 12h`，PC 实测拿到 `10.0.0.120`。LuCI 管理地址随之变为
  `http://10.0.0.1`；Breed 仍是 `192.168.1.1`。
- **2026-11-21 真实校园网认证成功**：EAPMD5，profile“厦门华厦学院”，
  服务器 `<auth-server-mac>`，欢迎语“认证成功: 欢迎使用厦门华厦学院网络”；
  守护进程状态 `authenticated`，25 秒后复查仍稳定。账号与密码不入库。
- WAN 由校园网 DHCP 下发 `<wan-ip>/17`，网关 `<gateway>`，
  DNS `172.22.22.2/3`。路由器 ping `223.5.5.5` 3/3（约 21ms），
  PC 走 LAN 源地址 ping 也 3/3；DNS 经 `10.0.0.1` 解析正常。
- `servers list` 在会话存活期间为空是预期行为：`record` 在会话结束后
  才写 `servers.json`，不影响认证与联网。
- 2026-11-21 无线已启用：2.4G `ZhangCampus-2.4GHz`（自动信道，实测
  信道 1，HT20）；5G `ZhangCampus`（信道 149，VHT80）；均 WPA2-PSK /
  CCMP，country `CN`，桥接 `lan`。PC 扫描确认两个 SSID、信号 99%。
- 2026-11-21 完整认证循环：`logoff` → `idle`（已注销）→ `auth` →
  认证中（清理旧会话）→ 已认证（欢迎语 + server MAC），随后 ping 3/3。
  下线后交换机仍有几秒放行窗口，短时间内 ping 仍通，属校园网侧策略延迟。
- 2026-11-21 安全加固：root 密码已设置（不记录）；rpcd login 密码改为
  `/etc/shadow` 的 crypt hash（`$p$` 明文格式在该构建不可用，改 hash 后
  LuCI 登录恢复）；dropbear 与 uhttpd 只监听 `10.0.0.1:22/80/443`；
  wan zone input 改为 DROP，并新增 `Block-WAN-SSH/HTTP/HTTPS` 显式
  DROP 规则；旧 `root/root` LuCI 登录已失效，SSH 旧密码被拒。
- 约束边界已纠正：纯用户态/无 kmod 只针对认证器 ipk；固件包含
  UA3F/DoH/防检测 kmod/Vantage 主题。旧“UA3F/DoH 已移除”表述已删除。
- **2026-11-21 最终 sysupgrade（保留配置）**：OpenWrt 24.10 正常；
  Vantage 主题 + app 默认；DoH 单实例 5053；UA3F 3.7.0 运行，
  NFQUEUE 只排队 TCP SYN（`HOOK_TCP_SYN`），TCP timestamp/window 开启；
  IPID 由 nftables `ip id set 0` 内核改写；`disguise=full`。
  `ruijie-auth probe` 实测“在线”（4 个 TCP 53 目标中
  223.5.5.5:53、114.114.114.114:53 可达）；认证稳定，无重认证循环；
  LAN 客户端经路由器 ping/DNS 正常；CPU 95% idle、load 1.06。
- **CPU/IPID 结论（2026-11-21）**：UA3F 原 IPID 规则把
  `ip id != 0` 的所有 TCP 包送入 NFQUEUE（402,838 包 / 324MB，
  UA3F 74% CPU，load 5.37，仅 10% idle），平板和电脑同时在线即卡顿。
  关闭 UA3F IPID 后只剩 SYN（449 包），CPU 95% idle。为不降低防护，
  `ruijie-disguise` 在 nftables 中执行 `ip id set 0`，与 UA3F 原行为
  等价且内核开销接近零。IPID 是 IPv4 分片标识；多设备 NAT 下的 IPID
  模式可被用于指纹共享，写 0 隐藏该模式（分片流量设 0 可能影响重组，
  校园 TCP 普遍 DF，无影响）。
- **desync reorder 破坏移动端 TCP（2026-11-22）**：UA3F `desync_reorder=1`
  会把 80/443 新连接前 8 个包（总量 <1500 字节）重排来对抗 DPI。Windows
  的 TCP 栈靠重传能恢复（有线与 Wi-Fi 都实测 HTTP 200），但 Android/iOS
  直接超时：一加 Ace 5 与平板所有网页 `ERR_CONNECTION_TIMED_OUT`，同一个
  SSID 上的 Windows 笔记本却完全正常；`/etc/init.d/ua3f stop` 后移动端
  立即恢复。默认改为 `desync_reorder='0'`，只保留 TTL / TCP timestamp /
  TCP window 这类单包字段改写。另外 USB/4G 出口不做流量检测，UA3F 在该
  出口没有意义，4G 模式下可直接 `ua3f.enabled=0`。
- **外网探测（学习 NetworkGuardian）**：管家默认用 4 个公共 DNS 的
  TCP 53 + ICMP，Npcap 二层直发，任一 TCP 回复（SYN-ACK/RST）或 ICMP
  回复即在线，quorum=1，2s/轮 3.5s；另有 HTTP/HTTPS 回退（NCSI
  connecttest 含 body marker、Baidu/Bing/QQ、gstatic/MIUI
  generate_204），检查状态码、重定向与门户劫持。认证器用等效用户态
  实现：TCP 53 四目标并行主探测 + MIUI 204 回退，`ruijie-auth probe`
  可自检；不再依赖百度。
- **日志页修复**：旧页 `fs.read` 被 ACL 拒绝；新增 `ruijie-auth log`
  与 `logs2.js`（`fs.exec`），菜单 logs 指向 logs2 以绕开旧 JS 缓存。
  实机 `fs.exec` 返回完整中文日志，页面 HTTP 200，翻译含“日志读取失败”。
- UA3F 没有官方 LuCI；详细参数在 `/etc/config/ua3f`，认证器 LuCI 的
  “帧伪装”提供 off/basic/full（full 启停 UA3F）。

## 8. 已知问题 / 限制

1. PEAP/EAP-TLS 没有真实 RADIUS 端到端验证；证书策略待确认。
   EAP-TLS 需要客户端证书，OpenWrt 版尚未提供证书配置入口。
2. WPA2-Enterprise 只验证列表，创建/连接需实验 AP。
3. SAM 报文布局未复现，只有探针/DES 工具；SAM key/IV 来源已实证
   （ENCRYPT_KEY/ENCRYPT_IV 属性）。
4. `password-change`、`config-update` 未实现（无证据）。
5. PEAP vendor segments 中 6 个未还原段函数（FUN_0051a510/00518bc0/
   0051bec0/0051bf40/0051bdb0/0051c020）待补；0x5F 凭据段已锁定。
6. 原版 GetClientVersion/GetMACAddr/GetIPv4Info 需要设备/全局版本状态，
   Unicorn 无法构造（GetServiceName/GetDHCPAuthPhase 已差分）。
7. GUI 单实例互斥锁：若生产 GUI 在运行，开发构建会静默退出（正常）。
8. 服务已以 `RuijieCampusAuth` 名称运行；若重新构建部署，仍按
   “停服务/GUI → 复制 → `service install`”流程执行。
9. MSCHAPv2：C# 通过 RFC 2759 官方向量；原版 CEapPEAPThread 内部函数
   依赖 TLS 引擎状态，无法零状态直调，未做二进制差分。
10. C# 缺 MSCHAPv2 AuthenticatorResponse（S=）校验（服务端 Success
    消息验证）——待补。
11. 校园账号通常只允许一个在线会话；同一账号在多台设备同时认证会
    互相顶下线。交叉测试前必须让旧客户端 Logoff。
12. NetworkGuardian 的 Npcap 原始探测跟随 Windows 默认路由；当 WLAN
    成为默认出口时，对非默认校园网卡的探测会误报离线。服务侧源 IP TCP
    复核已兜底；若要让其自身显示在线，需让校园网卡成为默认出口，或给
    探测目标加经校园网卡的静态路由。

## 9. 安全/运维注意

- 凭据：账号密码 DPAPI；调试日志对 password/token/key/iv 脱敏。
- 接管：IFEO `RuijieTakeover`（兼容旧版本标记）；服务名迁移会删除旧服务。
- 协议实验默认关闭，手动触发；DHCP release/无线变更需要确认。
- 账号重试有限制，避免触发服务器锁定。
- 日志轮转：服务 10MB、GUI 5MB、debug 10MB。

## 10. 文档索引

| 文档 | 内容 |
|---|---|
| `README.md` / `README.zh-TW.md` / `README.en.md` | 三语项目说明；简中为默认入口 |
| `ABOUT.md` | 中英双语项目简介与 GitHub About 文案 |
| `docs/MANUAL_CSHARP.md` | C# 版操作手册 |
| `docs/MANUAL_PYTHON.md` | Python 版操作手册 |
| `docs/MANUAL_OPENWRT.md` | OpenWrt 版操作手册 |
| `docs/REVERSE_ENGINEERING.md` | 官方客户端完整逆向报告 |
| `docs/DIFFERENTIAL_TESTING.md` | Unicorn 直接调用 + 差分方法与结果 |
| `docs/ADAPTATION.md` | 新学校适配、增量 provider、算法切换规则 |
| `docs/GENERICIZATION.md` | 通用化改造与延期项 |
| `docs/protocols/*.md` | 各协议证据、字段、实现、未知项 |
| `docs/OFFICIAL_CLIENT_FEATURE_MATRIX.md` | 功能矩阵与落位 |
| `docs/OPENWRT_PORT.md` | C# → OpenWrt 移植对照与验证 |
| `docs/OPENWRT_BUILD_ENV.md` | OpenWrt 构建、镜像与 QEMU 测试记录 |
| `docs/OPENWRT_FEASIBILITY.md` | OpenWrt 早期可行性评估（历史决策记录） |
| `docs/MODEL_PORTFOLIO_AUDIT.md` | 路由器机型覆盖审计、体积分层与优先适配清单 |
| `docs/WAVE1_BUILD.md` | Wave 1 15 个 mipsel 机型的构建结果与校验 |
| `docs/WWAN_STA_WATCHDOG.md` | HXXY-WiFi STA 3 秒无限重连守护：证据、实现、验证 |
| `docs/USB_WIFI_SLOT.md` | USB 网卡槽位按物理路径自动绑定、死节清理与信道/txpower 坑 |
| `docs/QOS_FAIR_SHARE.md` | 局域网按主机公平分配 + 低延迟整形（CAKE 锚定 br-lan，随上行源自适应） |
| `docs/protocols/README.md` | 逐协议档案索引 |
| `docs/FROZEN_DEPLOYMENT.md` | 部署、升级与运行环境记录 |
| `profiles/README.md` | 档案字段、正式档案与导入 |
| `tools/re_diff/README.md` | Unicorn 原版函数差分工具 |

## 11. Git

- 分支：仅 `main`（本地与远端一致，临时特性分支已合并并删除）
- 默认分支：`main`
- 远端：`origin https://github.com/FairyXH/RuijieCampusAuth.git`
- 当前 HEAD 以 `git log` 为准。
- 主要节点：OpenWrt 认证链复核与三份真实尾包向量；README 论文式重写与
  全文档索引；仓库路径迁移；文档与 Python 包去校名化；真实桥接端到端
  认证与 `v0.9.1` 修复发布。

仓库已从旧路径迁移到
`D:\Files\Develop\Cross-Platform\RuijieCampusAuth`，源码内容与远端历史不变；
`feat/debug-protocols`、`feat/openwrt-r3g`、`feat/ruijie-private-tail`
已并入 `main` 并删除。

## 12. 下一步

1. PEAP 完整 vendor segment：补齐 6 个未还原段函数
   （FUN_0051a510/00518bc0/0051bec0/0051bf40/0051bdb0/0051c020）。
2. 实验 RADIUS/AP 验证 PEAP 与 WPA2-Enterprise。
3. 抓取真实 SAM 交互，用实证的 key/IV（ENCRYPT_KEY/ENCRYPT_IV）补
   `SamDirectClient` 报文编解码。
4. 补 MSCHAPv2 AuthenticatorResponse（S=）校验。
5. 部署新构建：停旧服务/GUI → 复制到 D: → `service install`（迁移服务名）。
6. OpenWrt 现场验证：R3G 实机刷入镜像，导入学校档案；x86_64 QEMU
   桥接真实校园网已完成认证与 LuCI 验证，PEAP 学校补一次隧道抓包。
7. Python 服务宿主打包（`python/build.ps1` + PyInstaller）与 Linux systemd
   包装待实机验证。

差分校对工具链：`tools/re_diff/full_diff.py`（Unicorn 直调原版）+
`tools/csharp_diff/`（C# DiffRunner）；差分原始数据在
`build/capture/`（live-auth.pcap、original-parse-truth.json、
tail-compare.json、full-diff-report.json）。

## 13. 2026-11-21 精简全功能固件（0.10.0）

目标：USB 全功能 + R3G 板载 + 插件依赖 + 打印机，砍掉无关 kmod，保持
插件功能完整；刷入后远程 sysupgrade，并做真机回归。

- 包集：237 个 kmod（依赖闭包，`scripts/kmods-r3g.txt`），只保留
  USB 全功能、ext4/f2fs/exfat/NTFS3/Btrfs/XFS、USB Wi-Fi、串口/网卡/
  音频/视频/HID/打印机、R3G 板载和插件依赖。完整 feed 清单保留在
  `kmods-all.txt` 对照。rootfs squashfs 53,279,744；rootfs0 55,967,744；
  sysupgrade 56,474,746；overlay 首次启动约 49.5MiB。
- 上行：mwan3 校园 WAN → `usbwan` → `wwan`。实测一加 Ace 5 RNDIS
  识别为 `eth1`、取得 192.168.87.x；`ip link set wan down` 后 mwan3
  自动切到 usbwan 并保持上网，wan 恢复后切回并重新认证。
- mwan3 rule 必须写 `use_policy`，写成 `policy` 会让整个 failover 静默
  失效：`mwan3_rules` 链为空，流量不打 0x200 标记，全部落 netifd 主表。
  主表里未设 metric 的 wan 默认路由（metric 0）压过 `usbwan` 的
  metric 100，于是 wan 链路层仍 up、只是对端不响应（ping/ARP 全失败）时，
  客户端收到 `Reply from <wan 地址>: Destination host unreachable`。
  `zz-r3g-defaults` 已强制 `delete policy` + `set use_policy=failover`，
  修复旧 overlay 里遗留的错误字段。
- 认证器：默认 `device=wan`。`auto` 在手机插上后会把 `eth1` 当校园
  WAN，导致状态变“暂停”；首次启动脚本用 UCI 钉死 wan。
- QoS：SQM/CAKE 95/95 Mbit（校园线 100Mbps 的 95%），
  dual-srchost/dual-dsthost。SQM rc.d 链接在 sysupgrade 后可能丢失，
  `r3g-defaults` init 会按 `sqm.wan.enabled=1` 恢复。
- 统计：vnstat DB 在 `/etc/vnstat`（SaveInterval 5），nlbwmon 在
  `/etc/nlbwmon`（commit 1h）。vnstatd 首启可能先于 DB 可写而退出，
  `r3g-defaults` 每次启动重新 add wan/br-lan 并 restart。
- 打印：`kmod-usb-printer` + `p910nd` + LuCI，TCP 9100；
  `20-p910nd` 在 USB 打印机 add 后等待 `/dev/usb/lp0` 并重启服务。
  无打印机时服务为 “active with no instances”；模拟 lp0 时 9100 监听通过。
- 自动重启：watchcat，`ping_reboot`，6 小时无 ping、pinghosts
  223.5.5.5/119.29.29.29，forcedelay 30，避免抖动重启循环。
- USB/IP：usbipd 3240 + usbip/usbip-server/client + `usbip-share`。
  手机绑定会触发 USB 重新枚举（bind 完成但随后 disconnect），
  ADB/存储导出需设备不重置；功能与 CLI 已装好。
- USB Wi-Fi：MT7921U（0e8d:7961）识别为 `radio2`（5G），实开
  `USBTEST-5G` AP 成功，随后恢复 disabled。
- 防检测：UA3F desync reorder=1（1500/8，80/443）实测 HTTPS 正常、
  CPU 0%/空闲 93%；inject=0，TTL 1/2/3 均导致 TLS EOF，不能默认开。
- OpenClash：核心/GeoSite 只在 rootfs；`luci-openclash` 的 keep.d
  被 `r3g-defaults` 改为只保留 config/custom/overwrite/rule_provider/
  proxy_provider/history，避免 sysupgrade 把 72MB 复制进 overlay。
- uhttpd：监听 0.0.0.0:80/443；绑定 10.0.0.1 会在 LAN 地址晚就绪时
  崩溃循环。WAN 侧仍由防火墙拒绝。
- 首次启动兜底：`/etc/init.d/r3g-defaults`（S99）在
  `/etc/uci-defaults/zz-r3g-defaults` 仍存在时执行并删除；解决
  sysupgrade 保留 overlay 时 uci-defaults 不执行的问题。
- 中文：luci.main.lang=zh_cn；补 `luci-i18n-firewall-zh-cn`、
  `luci-i18n-package-manager-zh-cn`；OpenClash/UA3F 的 lmo 随包。
- 产物：breed 64,356,352（561d3590...）、sysupgrade 56,474,746
  （5e9215d5...）、kernel1 3,181,020（f1718d09...）、rootfs0
  55,967,744（65e3bfb0...）、ipk 2,741,830（6f04f52f...）、manifest
  15,633（ca9d039b...）。
- 回归：构建/校验/离线 chroot 通过；真机多次 sysupgrade；冷启动后
  认证、SQM 95M、UA3F reorder、uhttpd、usbipd、watchcat、统计和
  overlay 余量全部保持。未接真实打印机；USB/IP 手机绑定受设备重置
  限制，需换稳定设备复测。

### 13.1 2026-11-21 最终修订

- mwan3 原用 `connect.rom.miui.com/generate_204` 跟踪，实测每约 30 秒
  online→offline→connecting→online 抖动；`flush_conntrack=1` 每次清空
  所有连接，多设备时大面积卡顿。改为 ICMP 223.5.5.5/119.29.29.29，
  down/up=3/2，实测连续 6 分钟 online 无切换。
- 认证器关闭成功后主动重认证：`reauth_interval=0`、
  `proactive_reauth=0`；服务器发起的重认证仍应答。
- 新增 00:00-06:00 认证关闭时段 `quiet_window/quiet_start/quiet_end`。
  实测 20:06-20:08 临时窗口：状态显示“校园网认证关闭时段”，窗口结束
  自动重新认证成功。
- 探测改为四台公共 DNS 并行真实 DNS 查询（默认 www.baidu.com），
  任一成功即在线；TCP 53 兜底；再用百度/Bing/QQ HTTPS 二次确认。
- Go 二进制内嵌 `time/tzdata`，procd 设置 `TZ=Asia/Shanghai`；修复
  之前日志/quiet window 按 UTC 运行的问题。
- NetworkGuardian 显示有线离线的根因是 Windows 有线网卡被我改成静态
  10.0.0.120 且无默认网关；恢复 DHCP 后 Guardian 的 per-interface
  探测为 online、outletMatchesPolicy=true，默认出口回到有线
  （effective metric 11，WiFi 13）。
- 最终产物：breed 64,487,424（9d6f01c9...）、sysupgrade 56,546,426
  （243621d6...）、kernel1 3,181,020（f1718d09...）、rootfs0
  56,098,816（d64f735a...）、ipk 2,848,622（adf4bad1...）、manifest
  15,633（ca9d039b...）、mipsle 8,061,143（9849e0c2...）、amd64
  7,352,504（7f4bf5c9...）、lmo 8,076（8b0ac639...）。
- 最终镜像已在 R3G 刷入并验证：认证、DNS 探测、SQM 95M、mwan3 稳定、
  HTTPS、UA3F reorder、uhttpd、usbipd、overlay 49.5MiB 均正常。

## 14. 2026-11-22 校园网掉线+反复重连诊断（账号互顶）

现象：R3G 上会话每隔 0.5-1.5 小时被静默踢掉（无 EAP-Failure、无服务器
重认证请求，流量直接黑洞），守护进程探测到掉线后重连成功；掉线时出现
6-7 秒一轮的连续互踢「风暴」（每场 7-13 轮、持续 40-90 秒），风暴尾常
伴随 1-2 次「认证失败（服务器未返回可读原因）」。

- **根因是账号共享互顶，不是协议缺失。** 关键证据：Identity 提交后服务
  器不进 MD5 直接回 EAP-Failure（12:45:57、16:30:39、20:52:46 各一次）
  ——这是「账号已在别处在线」的服务器拒绝签名，与 2026-11-20 多端互顶
  记录一致。风暴=对方客户端与本端守护进程互相顶下线后各自秒级重连。
  本端会话无任何 keepalive/心跳也稳定持有 79-91 分钟（13:23→14:49、
  14:50→16:19、17:52→19:19、19:21→20:52），若缺必需心跳会按服务器
  固定周期被回收且重认证不会被拒，故排除。
- **对方节奏**：约每 90 分钟主动重认证一次（对方客户端的
  SU_REAUTH_INTERV 或刷新周期），每次触发一场战争；上午为 16-18 分钟
  一次（对方活跃使用中）。
- **排除本机 Windows 服务**：`RuijieCampusAuth` 服务全天在路由器 LAN
  （10.0.0.120→10.0.1.120）后运行，NG-TMP-0000 上无认证服务器，自
  11-21 00:22 后零成功认证，踢不到人；但其 Guardian 离线误报触发空转
  重认证循环（建议停用或改配置，见下）。
- **探测节奏实测**（nftables output 计数）：当前会话每 ~33s 一波探测
  （DNS A/AAAA×4 目标并行 + TCP53/HTTPS 兜底），check_interval=30 已
  生效；6-7s 风暴周期是旧会话以默认 check_interval=2s 运行（当时 UCI
  尚未写入该键）+ 黑洞探测耗时 4s 叠加而成。17:52 写入
  check_interval=30 后生效（当前会话实测确认）。
- **构建不一致（待修）**：`dist/openwrt/ruijie-auth_0.10.0_amd64` 由
  旧源码树构建（二进制内无 check_interval/quiet_window/
  proactive_reauth 解析 case），却因 COMMIT ldflags 覆盖打着
  0.10.0/4310534 版本号；mipsle（部署用）正常、字符串齐全。amd64 需
  从 HEAD 重建；版本号被 COMMIT 覆盖时不可作为源码依据，以二进制
  字符串指纹为准。
- **协议遗留（非根因）**：官方客户端有 DirComm 心跳体系（HELLO_INTERV
  0x59 / CLIENT_MSG_PERIOD 0x75 / DIRECT_COMM_HEARTBEAT_FLAGS 0x80 /
  MSG_CLIENT_PORT 0x6E=138），本项目未实现（功能矩阵 G1-7 缺失）。本校
  服务器未下发 HELLO_INTERV，非必需；若要还原官方行为或提高互顶竞争
  胜率（服务器可能优先保留有心跳的会话，未证实），可逆向 8021x.exe 的
  DirComm 心跳报文后补实现。
- **缓解**：根本解决=对方改用自己账号或错峰使用；本端 check_interval=30
  降低战争烈度但拉长掉线感知（最坏 ~34s），可按需折中到 10s；preempt=0
  保持（本端不主动挑起战争）。16:19 曾出现 /var/run tmpfs 满（
  status.json 写失败），当时有其他进程占用 /tmp，未复现，观察即可。

### 14.1 自助服务明细交叉定位（2026-11-22 晚补充）

用 SAM 自助明细（上线/下线时间+IP）与路由器日志交叉验证，修正根因结构
（路由器开机后 NTP 校时前日志慢约 25 分钟，已按明细校正）：

- **<wan-ip> = R3G**（MAC <router-wan-mac>，wan）。
- **10.80.2.86 与 192.168.137.112 = 同一台外部有线客户端（战争主犯）**。
  五次"同秒击杀"：10:57:34、12:34:59、16:25:44、16:30:28、21:17:15，
  每次该客户端上线瞬间路由器有线会话被顶掉；本端刷机离线窗口
  （10:17-10:55）它独占 38 分钟。192.168.137.112 是该客户端插线首次
  认证时私有尾上报的残留 ICS 地址（Windows 热点网段），拿到 DHCP 后
  变为 10.80.2.86；无线 PEAP 不上报 IP，故为有线设备。
- **10.80.5.145 = 外部无线设备①**（MAC `<external-client-mac>`），与有线
  合法共存（16:30-21:08 与路由器重叠 4h38m，证实 1 有线+2 无线政策）。
  其无线会话被 WLC 精确 88 分钟一踢（多次 1h28m±10s），重认证的
  60-90s 窗口内本端数据面中断但 SAM 会话记录不断——即下午
  14:49/17:49/19:19 三场探测风暴的真身（当时 check_interval=2s 连打
  8-10 轮重认证，SAM 将快速重认证合并进同一会话记录）。
- **10.80.6.160 = 外部无线设备②**：仅 20:03-20:10 出现，与 10.80.5.145
  每 15-25s 交替互踢（争抢 2 个无线名额）。
- 本机 Windows/手机/平板均不在明细中（全挂在本端路由器 LAN，DHCP 租约
  为证；Windows 的 HXXY-WiFi 档案当日未使用）。
- 结论修正：掉线=外部**有线**客户端抢有线槽（硬踢，同秒）+外部无线设备
  88 分钟 WLC 重认证引发账号级 ACL 抖动（软中断）。协议实现无缺失。

### 14.2 无线 STA 实验、Windows 热点与信道勘察（2026-11-22 深夜）

- **R3G 存在 STA 配置**：`wireless.wifinet2`（radio1/5G，HXXY-WiFi，
  PEAP+EAP-MSCHAPv2，identity=<account>，当前 disabled=1）。21:08:56
  启用→21:09:04 PEAP 认证成功（对应明细 21:09:15 无 IP 0 秒会话，STA
  未挂 network 无 DHCP）→21:10:52 移除。两次"5G AP 弹跳"（21:08:56/
  21:10:53 三客户端同秒掉线）=AP+STA 同 radio 重配置，非 DFS 雷达。
  STA 每次关联即用本账号做一次无线认证，在 1+2 政策下自耗名额。
  21:17:15 的 10.80.2.86 攻击发生在 STA 移除且 wpa_supplicant 静默
  之后，外部有线竞争者 X 结论不变。
- **本机 Windows 移动热点 "ZhangWindows" 在广播**（BSSID 76:13:EA:
  82:60:4F=本地连接*10/ICS 192.168.137.1，2.4G ch1，-13dBm 贴脸），
  与路由器 2.4G 同信道互踩；也是 192.168.137.x 网段实体的来源。
- **信道勘察（路由器权威扫描）**：5G 仅 7 AP——ch36 华为不卡5g(-76)、
  ch48 ZCF(-59)、ch149×4（校园 wy_5G+隐藏）、ch157 HXXY-WiFi(-67)；
  **52-64 与 100-140 DFS 块全空**。2.4G：ch1=6 AP（校园 Ruijie
  多 SSID 全家桶+自家热点）、ch4=1、ch6=2、ch11=6（另一台校园 AP）、
  ch13=1（华为不卡-60）。5G 维持 52（VHT80）；2.4G 最佳 ch13，次选
  ch6；DFS 运行时 mac80211 拒绝离信道扫描（勘察需临时挪非 DFS）。
- CN regdb 无 5470-5725（ch100-144）规则，非"空"而是"不允许用"；
  5G 真实选项仅 36-48 / 52-64(DFS) / 149-165。计划改 wireless-regdb
  源码去掉 CN 的 DFS 标志（OpenWrt 内核不校验 regdb 签名，自制
  regulatory.db 经 FILES 覆盖即可，重启生效）。

### 14.3 光遇"服务器繁忙"根因：ua3f-scope 强制开 desync_reorder（2026-11-22 深夜）

- 现象：换路由器+UA3F+DoH 后光遇（sky.exe）一直"服务器繁忙"。
- 根因：41a6bdf 的 `ua3f-scope`（cron 每分钟）在校园口有地址时**强制
  `ua3f.main.desync_reorder=1`**，把 2292e4c（reorder 破坏 Android/iOS
  的修复）整个短路。nft `DESYNC_REORDER_QUEUE` 实测 57k+ 包被重排
  （80/443 新连接前 8 包）。光遇登录的 HTTPS 服务器丢弃乱序 TLS 记录
  而非重传 → 登录失败。sysupgrade 保留的旧 overlay 配置叠加该动态
  逻辑，使"默认 0"的修复从未真正生效。
- 修复（提交 a36f31f）：ua3f-scope 不再强制开启 reorder，仅保留
  "校园口无地址时自动关闭"的方向；显式设 `desync_reorder=1` 才会在
  校园口保留。已部署 R3G（scp 覆盖 /usr/sbin/ua3f-scope，md5 一致），
  cron 恢复，实测 reorder=0 稳定、DESYNC 链消失、出口 scope 照常。
  关闭后光遇登录恢复正常。下次 ipk/固件构建自动带上。
- 遗留：`ip id set 0`（内核 postrouting）对分片流量仍是重组杀手，
  TCP 因 DF 无碍；若未来有 UDP 大包游戏/应用异常，优先查这条。

### 14.4 手动插件装回：SakuraFrp + 雷神，本地备份/恢复（2026-11-23 11:20）

- R3G 已装回两个非内置插件，均开机自启并运行：
  - **SakuraFrp Launcher 3.1.9**（`luci-app-natfrp`，`natfrp-service` +
    `natfrp-frpc`），监听由服务自己管理；LuCI 入口“服务 → SakuraFrp”。
  - **雷神加速器**（官方 `acc-gw.router.mipsel`，安装目录
    `/usr/sbin/leigod`），tproxy 模式，监听 **TCP 5588/10001**。
- overlay 实测：52.8MB 总，25.5MB 已用，24.6MB 可用。natfrp 安装体积
  42MB，UBIFS 压缩后约 14MB；雷神目录约 8.8MB。两个同时装得下。
- **SakuraFrp token 丢失**：旧 `/etc/natfrp/config.json` 不在 sysupgrade
  保留列表，`/etc/config/natfrp` 里的 token 早被 init 脚本清空；当前
  `config.json` 的 token 为空。服务能启动但没有隧道，需在 LuCI 重新
  填访问密钥（或从 SakuraFrp 控制台取），保存后重启服务。填好后必须
  再跑一次 `backup.sh` 把 token 收进本地备份。
- 雷神官方安装器把 fw4 误判成 iptables：它只检查 `/usr/sbin/fw4`，
  而本固件在 `/sbin/fw4`。补 `ln -sf /sbin/fw4 /usr/sbin/fw4` 后安装
  成功；`acc_firewall.ini` 仍为 `backend=iptables`，运行时通过
  `iptables-nft` 兼容层注入 nft 规则。已补
  `/etc/hotplug.d/firewall/99-leigodacc-restart`（fw4 reload 后重启 acc
  重新注入）；并恢复了 fw4 管理器的
  `/usr/sbin/leigod/leigod-fw4.sh fix-tproxy` 和每 5 分钟 cron。
  该 watcher 不是废弃脚本：官方引擎会把 `tproxy_ip` 硬编码成
  `10.20.30.40`，watcher 把 `/etc/config/acc_firewall.ini` 和
  `/tmp/acc/acc_core_conf.json` 拉回 LAN IP。当前已改为
  `tproxy_ip=10.0.1.1`，daemon/web 均以 `-l 10.0.1.1` 运行，
  `LeigodAcc` LAN→TCP 5588 放行规则保留。
- 新增 PC 端工作流（不把大包长期放路由器）：
  `D:\Files\Develop\OpenWrt\MiR3G_V1-Openwrt\tools\manual-apps\`
  - `backup.sh`：打包 `/usr/bin/natfrp-*`、`/etc/natfrp`（含 token）、
    `/usr/sbin/leigod`、`/etc/init.d/acc`、acc 配置和 fw4 hotplug，
    拉到 `Backup/manual-apps/<时间戳>/`，并保存包列表/哈希。
  - `restore.sh`：sysupgrade 后推回、装本地 ipk/依赖、解包、补防火墙
    规则、enable/restart 两个服务并验证端口。
  - 已实测 backup → restore 闭环通过；`natfrp.ipk`、`libpcap1.ipk`、
    `tc-full.ipk`、`leigod-official-install.sh` 放在
    `tools/manual-apps/packages/`。
  - 备份含 natfrp token，`Backup/` 和备份目录都不得上传网盘/公开仓库。
- 文档已更新：`tools/manual-apps/README.md`、工具包 `README.md`、
  `固件刷写教程.txt`、`openwrt/files/etc/custom-packages/README`
  （后者说明 PC 端备份优先，路由器缓存可选）。
- 2026-11-23 11:46 生成正式备份
  `Backup/manual-apps/20261123-1146/`（natfrp 14MB、雷神 3.4MB），
  并用它完整跑过 `restore.sh`：natfrp/雷神均 running、开机自启，
  `tproxy_ip=10.0.1.1`、`fix-tproxy` cron 与 fw4 hotplug 都在。
  唯一未完成项：natfrp token 为空，待用户填入访问密钥后重启服务并
  重新跑 `backup.sh` 把 token 收进本地备份。

## 15. 2026-11-26 静默窗口失效修复（0.11.5）

现象：00:29 已处在 `quiet_start=0`/`quiet_end=360` 窗口内，守护进程仍
每约 6 秒重试一轮，持续 40 分钟以上，`status` 显示「认证中 | 检测到
掉线，重新认证...」。

- **根因**：静默窗口只在 `daemon.loop()` 顶部按「会话之间」的粒度检查，
  而会话是常驻的（`runEAPMD5()` 的 `for { select }` 自持认证/探活/重启
  认证，正常永不返回）。00:00 窗口打开时会话正持有，`loop()` 再无迭代
  机会，所以窗口从未被求值。13.1 里 20:06-20:08 的实测之所以通过，是
  因为当时恰好处于会话结束后的 loop 迭代中。
- **证据**：完整日志中 `账号池加载` 仅 14 次且集中在 12:32-13:24 与
  23:23-23:24；`关闭时段`/`暂停认证` 出现 0 次；23:24:06 认证成功 →
  00:02:54 才出现首条「检测到掉线」。二进制字符串齐全，排除「旧构建
  不含特性」。
- **修复**：`supplicant` 新增 `KindQuiet` 与 `Options.Quiet/QuietPoll`
  （默认 30s），在 EAP-MD5 主 select、Tunnel 持有循环内自查窗口并
  `status("paused", "校园网认证关闭时段，暂停认证")` 后返回；`daemon`
  注入每次重新 `config.Load` 的 `Quiet` 闭包，`loop()` 新增
  `case KindQuiet: continue` 转入既有 `quietLoop`。手动 `auth`/`resume`
  置 `quietForced`，本轮不再被打断。
- **验证**：新增 `TestSessionStopsWhenQuietWindowOpens` /
  `TestSessionIgnoresClosedQuietWindow`，Windows 与 Ubuntu 均通过；
  路由器 00:58 部署后 `status` 立刻为「已暂停 | 校园网认证关闭时段
  （00:00-06:00）」，重启后 `正在寻找认证服务器` 计数为 0；06:00 边界
  实测自动恢复（05:59:48 最后一次 paused → 06:00:18 开始认证 → 成功）。
- **详情**：`docs/QUIET_WINDOW_RESIDENT_FIX.md`。备份二进制
  `/usr/sbin/ruijie-auth.bak-20261126` 留在路由器上用于回滚。
- **工具包与发布（2026-11-26）**：`MiR3G_V1-Openwrt` 根目录已换上
  0.11.5 全套（Breed `0db228ae`、rootfs0 `9980c147`、sysupgrade
  `dd55fc66`、manifest `5d872f26`、ipk `420134f6`；kernel1 未变
  `f1718d09`），旧 0.11.4 归档到 `Backup/firmware-2026-11-26/`；
  `checksums.txt` 覆盖当前版与两套备份共 19 项，全部校验通过；
  README 与《固件刷写教程》的版本、尺寸、静默窗口说明已同步。
  GitHub Release `v0.11.5` 发布整机固件、ipk、mipsle/amd64 静态二进制，
  C# 客户端沿用 1.0.0（本版无改动）。

## 16. 2026-11-27 HXXY-WiFi STA 重连守护

现象：路由器 2.4G STA（`wireless.wwan`，HXXY-WiFi，PEAP/EAP-MSCHAPv2）
半夜反复掉线，旧 watchdog 10 秒一轮但清不掉 supplicant 的
`TEMP-DISABLED`，实际不产生新尝试。

- **根因在校园网侧，不是配置或密码**：11-26 23:18:43 同配置同账号 PEAP
  成功并拿到 DHCP `10.80.1.102`；00:05:58 AP `Reason: 3=DEAUTH_LEAVING`
  踢人，00:06 起 PEAP 被拒；同时手动触发有线 EAP-MD5 报
  `未找到认证服务器`，有线 WAN 也 ping 不通网关。
- **有线/无线策略不同**：只有有线守护遵守 `quiet_start/quiet_end`
  （00:00–06:00），无线整夜无限重试。
- **关键机制**：单独 `wpa_cli enable_network` 返回 OK 但
  `[TEMP-DISABLED]` 不清除；`disable_network` + `enable_network` +
  `bssid_ignore clear` + `reconnect` 才能清标记并立刻发起新 EAP
  （00:25:08、00:28:16 实测）。
- **实现**：`openwrt/files/etc/wwan-watchdog.sh`（3s tick 状态机，无限
  重试，握手中不打断，`stall_reset=6`）、`etc/init.d/wwan-watchdog`
  （procd，START=97）、`etc/config/wwan-watchdog`（UCI 默认值）。
  `build-image.sh` 补 `S97wwan-watchdog` 链接；`build-ipk.sh` 安装三文件
  并把配置写进 conffiles。
- **实机**：已部署 R3G 并 `enable`，约 7–9 秒一次完整 EAP 尝试，日志节流
  （首条 + 每 20 条）。重启后由 S97 自启。
- 详情见 `docs/WWAN_STA_WATCHDOG.md`。ipk/固件版本号未改动，下次正式
  构建时再决定是否升版本。

## 17. 2026-11-27 USB 无线网卡槽位自动绑定

需求：扩展坞上的 MT7921AU（`0e8d:7961`）开一个开放 SSID `Openwrt`，
5GHz ch149。重新插拔后 AP 消失。

- **根因**：`wifi-device` 用物理路径索引 phy。扩展坞换口后路径从
  `usb2/2-1/2-1.2` 变成 `usb2/2-1/2-1.3`，`radio4` 的 `path` 失效，
  netifd 找不到 phy，AP 静默消失且不报错。
- **死节来源**：`hotplug.d/ieee80211/10-wifi-detect` 与
  `hotplug.d/net/91-usb-wifi` 都会在发现未配置 phy 时跑 `wifi config`，
  为每个新路径补一个 `band=6g + disabled=1` 的 `radioN`（CN 下 6GHz 全
  禁用，永远起不来）。这是 radio2/radio3/radio4 反复出现的来源。
- **实现**：新增 `openwrt/files/etc/hotplug.d/ieee80211/20-usb-wifi-slot`，
  在 phy 级 hotplug 上按 VID/PID 认卡，把 `radio4.path` 重指向当前路径，
  清掉指向已消失 USB phy 的死节（含其 iface），再 `network reload` +
  `wifi up radio4`（重试 3 次）。`91-usb-wifi` 增加 VID/PID 跳过，避免
  与槽位迁移重复 `wifi reload`。
- **实测**：`rmmod mt7921u` + `modprobe` 模拟重插，自动 `radio4 up on
  phy9`，落在 ch149；故障注入（假路径 + 假 `radio9`）也能自动纠正并清理。
- **信道坑**：MT7921 固件在 80MHz 块内吸附边缘主信道，请求 149→153、
  161→157；40MHz 同样，20MHz 不受影响。但**固件首次 set_channel 尊重
  请求值**，真实插拔（固件重载）得到的是 149，后续重配才漂到 153。
- **txpower**：`iw` 报 3 dBm 是 mt7921 不写回 `wdev` 的显示问题，实际
  `debugfs .../user_power` = 23，EEPROM HE80 为 26–27 dBm。
- 详情见 `docs/USB_WIFI_SLOT.md`。

## 18. 2026-11-27 板载 5G AP 关联失败（mt76x2e RX 挂死）

现象：`ZhangCampus`（radio1 / ch60 / VHT80）在客户端扫到 99% 信号，
但连接时卡在 `associating` 6 秒后失败，Windows 报「网络拒绝加入」。

- **判据一**：AP 侧 beacon 正常。用扩展坞的 MT7921U 做空口扫描，
  `ZhangCampus` 以 ch60 / VHT80 / center 58 / RSN PSK+CCMP 正常出现；
  Windows `netsh wlan show networks mode=bssid` 也报 99%。排除"AP 没起来"。
- **判据二**：配置文件正确。`netsh wlan show profile ... key=clear` 显示
  保存的是 WPA2-Personal / CCMP / `<YOUR_PASSWORD>@`，与 UCI 完全一致；
  `wpa_psk_file` 为空（正常，`wpa_passphrase` 单独生效）。
- **判据三（根因）**：`/sys/kernel/debug/ieee80211/phy1/mt76/` 下
  `tx_hang_reset: 1`、`agc: low_gain 1 / false_cca 46168`，
  station 表里客户端是 `associated: no / authorized: no` 的僵尸条目，
  hostapd 反复 `deauthenticated due to inactivity`。
  即 **RX 路径挂死：能发 beacon，收不到客户端的认证帧**，所以客户端
  一直等不到 auth response，最终"拒绝加入"。
  诱因是 18:57 的 `ieee80211 phy1: Hardware restart was requested`。
- **修复**：`wifi down radio1` → `rmmod mt76x2e` → `modprobe mt76x2e`
  → `wifi up radio1`（phy1 → phy10，PCI 路径不变，radio1 自动重绑）。
  `wifi down/up` 只重启 hostapd，动不了驱动，**必须重载模块**。
- **验证**：客户端 10.0.1.214 关联成功，`authorized/authenticated/
  associated` 全 yes，-24 dBm，866→351 Mbps，ping 网关 0ms、
  ping 223.5.5.5 22ms。
- **易误读**：`rx-queues` 的 `hw-queued 255` 是满环待收，属正常；
  `Bss Load channel utilisation 60%` 是 RX 挂死导致 CCA 恒忙的**症状**，
  不是邻频干扰（邻居 `ZCF` 在 ch44，80MHz 块 36–48，与 ch52–64 不重叠）。

## 19. 2026-11-29 出口切到 USB 安卓共享 + 幽灵 BSS/STA 抖动修复

现象：夜间 Wi-Fi 客户端"上不了网"；希望出口固定走 USB 里的安卓共享。

现场实测（00:50–01:15，R3G 已连续运行 3 天 12 小时）：

- `ruijie-auth` 处于静默窗口（`status.json` state=`paused`，消息
  「校园网认证关闭时段（00:00-06:00）」）。校园 `wan` 有地址
  `172.18.28.39/17`，但 ping 网关 `172.18.0.1` 与 `223.5.5.5` 全丢，
  该出口是死的。
- `mwan3` 已判定 wan offline / usbwan online，failover 生效；路由器
  自身与客户端实测出口都是 `120.32.222.53`（福建电信，手机蜂窝）。
  即"完全没有网"并不成立，坏的是**旧连接**和两个后台循环。
- **幽灵 BSS**：`ubus list` 里除在用的 `hostapd.phy10-ap0` 还有
  `hostapd.phy9-ap0`（MT7921U 早已拔掉，`radio4` 仍 `disabled=0`），
  hostapd 每 6 秒 `Failed to set beacon parameters`，16KB logread
  只剩约 8 分钟历史。`wifi down radio4` 后报错立即停止，`phy10-ap0`
  上的两个客户端不受影响。
- **STA 抖动**：`wwan`（HXXY-WiFi）在静默窗口内仍每 6 秒重连，
  netifd 每次 `Interface 'wwan' is now down`，mwan3 hotplug 跟着抖；
  load average 2.12，dmesg 被 `phy0-sta0` deauth 刷满。
- 另发现 `/tmp/sta-test.conf` 的调试版 `wpa_supplicant -i sta0 -dd`
  残留进程（早期 STA 实验），已 kill。

改动（已部署 R3G，配置备份 `/root/cfg-backup-20261129-0105`）：

- `wireless.radio4.disabled=1`（拔卡状态）；`20-usb-wifi-slot` 在
  `0e8d:7961` 的 phy 接入时把 `disabled` 改回 `0` 再 `wifi up radio4`。
- mwan3 成员 metric 对调：`usbwan_m2_w1=1`、`wan_m1_w1=2`，策略仍是
  `failover`，只是顺序反过来。netifd 主表 metric：`usbwan=10`、
  `wan=20`，未打标的流量也从 tether 出去。
- `wwan-watchdog` 新增 `quiet_interval=60`：`status.json` 报 paused 时
  按 60 秒重试，窗口结束立刻恢复 `interval`。`sh -n` 通过。
- 出厂脚本同步：`/etc/config/mwan3` 成员 metric、`zz-r3g-defaults`
  强制 metric（覆盖旧 overlay）、`90-ruijie-usbwan` 新建 usbwan 用
  `metric=10`。

验证：

- `mwan3 policies` → `usbwan (100%)`；`ip route` 主表 `eth1` metric 10
  优先于 `wan` metric 20；`/proc/net/nf_conntrack` 里 447 条流打
  0x200、仅 2 条 0x100（路由器自身 IGMP）。
- 客户端 HTTP 200，出口 `120.32.222.53`；`phy10-ap0` 两个站点
  `authorized/authenticated/associated` 全 yes，AP 计数持续增长。
- 90 秒观测：`Interface 'wwan' is now down` 无新增，beacon 报错 0，
  load average 2.12 → 0.64。
- 误判提醒：Windows 同网段有两条接口时会话走 metric 更低的那个，
  `curl --interface 10.0.1.214` 并不保证走 Wi-Fi；判断 Wi-Fi 是否
  转发要看 `iw dev phy10-ap0 station dump` 的该站点 tx/rx 增量。

遗留：

- `flush_conntrack=1` 实际无效：镜像里没有 `conntrack` 可执行文件
  （`conntrack-tools` 未装），mwan3 的 flush 静默失败。要真正生效需把
  `conntrack-tools` 加进包集；否则切换时旧流只能靠超时自愈。
- `netifd: wwan ... notify_proto ... Permission denied` 随退避降到
  60 秒一次，wwan 的 DHCP 回调仍不通，未深挖。
- 想改回「校园优先」：把两个成员 metric 换回 1/2 并 `mwan3 restart`。







## 20. 2026-11-29 局域网公平分配与低延迟整形（CAKE on br-lan）

需求：单台设备下载不得占满链路；多台同时使用时按**在线负载**均分（空闲设备不
占份额）；满载延迟对所有人保持低位；wan / wwan / usbwan 随时增删要自动跟随。

结论与落点（详见 `docs/QOS_FAIR_SHARE.md`）：

- SQM 挂 wan 做不到按主机均分。下载走 wan ingress → IFB，而 tc ingress 在
  PREROUTING 之前，包未 DNAT、无 conntrack；cake 的 `nat` 依赖
  `skb->_nfct`（`sch_cake.c: cake_update_flowkeys()` 里
  `nf_ct_get_tuple_skb()` 直接 return false），于是 `dual-dsthost` 退化成
  按流均分。仓库早先「SQM 挂 wan 98M→46M」的注释即源于此路。
- 改为把 SQM 锚定在 `br-lan`：egress 是下载（已 DNAT，`dual-dsthost`），
  ingress/IFB 是上传（未 SNAT，`dual-srchost`）。两个方向都带真实主机地址，
  且整形点与上行源解耦。
- 方向映射是反的：`sqm.lan.download` = 客户端上传，`sqm.lan.upload` = 客户端下载。
- 档位：下载 85000 kbit、上传 55000 kbit。wan 口协商 100M，实测净荷约 87M；
  上传满速时网关 12% 丢包 / 35ms，压到 55M 后 0% / 9.6ms。
- 自适应：`sqm-uplink-sync` 按 `ip route get` + ubus `l3_device` 反查逻辑接口，
  查 `sqm_uplinks` 档位表后用 `tc qdisc change` 热更新；hotplug ifup/ifdown
  （延迟 4s 复查）+ rc.local + 每 2 分钟 cron。表外源按链路速率 90% 兜底，
  取不到合理值则保持原状，并有 >=1000 kbit 下限防止误读限死全网。

实测（满载下载，路由侧探针）：

- 网关延迟 34ms/76ms → **4.4ms/9.1ms**
- 外网延迟 108ms/203ms（25% 丢包）→ **26.0ms/31.5ms（0% 丢包）**
- 吞吐 65~86 Mbit（受镜像端限制），CPU idle 63%，无额外压力
- `ifdown wan` 实测：档位切到 wwan 的 15M/20M，`ifup wan` 恢复 85M/55M

坑与遗留：

- `linklayer 'ethernet'` 对 cake 不生效（未设 `linklayer_adaptation_mechanism`），
  显示 `noatm overhead 0`；85M IP 速率对应 L2 约 85.8M，仍在 100M 之内。
- br-lan 整形不区分外网与局域网互传，1G 有线口互传同样受 85M 约束。
- 内核未编译 `veth` / `macvlan`，无法在路由器上伪造第二台主机验证分流比例；
  钩子位置已用 `tc -s` 计数实证（50MB 下载 → egress +54.8MB、ingress +2.0MB）。
- 每 2 分钟 cron 兜底来自 `openwrt/files/etc/crontabs/root`；仓库版缺 leigod 那行
  （路由器上实际存在），未补齐以免混入无关变更。

## 21. 2026-12-03 netalive：校园网空闲保持插件（0.1.0）

需求：仅在其他设备空闲时产生受限速的持续哑流量防踢线；其他设备一用网
立即让行；自身流量绝不计入"忙碌"判定（防震荡）。设计审查先过一轮
（用户逐项拍板：一体 ipk、混合空闲口径、基本设置命名、egress 兼容逻辑口/
设备名、探测+手动测试都要、状态面板要、国内预置源）。

落点（详见 `docs/NETALIVE.md`）：

- `openwrt/netalive/`：Go 本体（module `netalive`，仅 golang.org/x/sys）。
  关键机制：SO_MARK 0x4E41 + 独立 nft 表 `inet netalive` 四路计数
  （postrouting meta mark 分 self/other_tx；prerouting ct mark 分
  self/other_rx——下行回程靠 output 链写 conntrack 认出）；令牌桶限速；
  状态机 watch→probe→active→cooldown/backoff（空闲 6s 确认、让行单采样
  即时、冷却 5s、退避 60s）；UCI mtime 热重载；ubus l3_device 解析出口。
- `openwrt/luci-app-netalive/`：三视图（基本设置+实时状态轮询、下行源、
  上行源，GridSection+form.Button 每行"测试"）、menu.d、acl.d（fs.exec
  CLI + read status.json）、po/zh_Hans 全译。
- `openwrt/scripts/build-go-netalive.sh` / `build-ipk-netalive.sh`：仿
  ruijie-auth 管线（CGO=0 mipsle softfloat、po2lmo、外层 tar.gz ipk、
  conffile /etc/config/netalive、postinst HUP rpcd）。
- VM 接入变更：VMware 现为 **NAT**，`root@192.168.247.134`
  （密钥 `D:/Important/SSH/vm_ubuntu_26`，Go 1.25.5 / Ubuntu 26.04.1）。
  同步用 tar-over-ssh；R3G 传文件用 `ssh 'cat >'` 管道（无 sftp-server，
  scp 会失败）。

验证：

- `go test ./...` 全绿（含 -race、httptest 集成测试需 root 的 SO_MARK）。
  过程中修掉两个真 bug：pacer 令牌桶上限=速率导致 n>rate 时死等（上限改
  max(rate, n)）；probe 未在采样窗口截止+流的首字节/终态不报（1s 粒度太粗）。
- R3G 实机：66.9 Mbps 家庭下载全部入 other、self 恒 0；probe 4 Mbps 限速
  零漂移、3.56s 墙钟；激活后 2.00 Mbps 稳跑；LAN 客户端打流 → ≤2s 让行
  （原因入档）；配置热重载；LuCI 三视图 200 + zh-cn lmo。
- 路由器已装 `netalive 0.1.0`（`ipk/` 树有 SHA256SUMS），**默认 enabled=0**，
  想启用在 LuCI「服务 → Network keep-alive」打开。

预置源结论：下行 4 家国内镜像实测可用（阿里云/华为云/腾讯云/北外，
禁用态预置）；上行无稳定国内公共端点（CF __up 被出口 403、LibreSpeed
公共实例不可靠），文档给 speedtest-go 自建方案（VPS 单二进制，
`--enable-upload`）。

遗留：

- 多架构出包未做（build-arches-netalive.sh 可仿 build-arches.sh）；
  首个验证机型 mipsel_24kc 已够 R3G 用。
- 上行链路未实测（无源；待 VPS 自建后用 LuCI"测试"按钮验证）。
- 长跑（24h 内存/CPU/闪存零增长）未做。
- 饥饿边界（keep≥链路1/4）与 flow_offloading 开启场景仅在状态页警告，
  无运行时守卫。

### 21.1 2026-12-03 晚：0.2.0（节点池导入 + 苹果 CDN + 视图修复）

用户反馈三件事，全部落地（`70c74fb`，路由器已装 0.2.0）：

1. **苹果 CDN 下行源**（用户指定的 IPSW URL）：路由器实测 4.07 Mbps@4
   限速、DNS 走 alikunlun（阿里昆仑 CDN，福建电信节点）、纯 HTTP 近零
   CPU。已加入路由器（enabled=1）与默认配置预设。2.9G 单文件 = 一条
   长连接跑到底，是首选下行源。
2. **基本设置页 [object Promise]**：LuCI `form.Map.render()` 在挂起的
   save/apply 往返中返回 Promise，直接塞进 E() 子节点就打印
   [object Promise]。修复：`Promise.resolve(m.render()).then(...)`
   包一层再拼 DOM。两个源列表页的返回值同样改为该模式（预防同款问题）。
3. **ecsspeed 节点池**（用户建议）：其可用数据在
   `spiritLHLS/speedtest.cn-CN-ID`（CSV：pingUrl/downloadUrl/uploadUrl，
   每日刷）。三个环境事实塑造了实现：校园网直连 raw.githubusercontent
   不通但 **jsdelivr 可达**（默认列表 URL 走 jsdelivr）；校园 DNS 对
   jsinfo.net 区域 NXDOMAIN（导入用 223.5.5.5/119.29.29.29 公共解析，
   socket 也打 mark）；节点 IP 会轮换（URL 重写为 IP 存 UCI，失效表现为
   源轮换失败，重跑导入即可）。新 CLI `netalive nodes`（--direction/
   --probe/--keep/--seconds/--dry/--json）+ LuCI 两页"从节点池导入"按钮。
   `internal/nodes` 有 CSV 解析/URL 重写/uci batch 写入的单测。
   实测：57 在册节点中本网络视角仅南京电信可用（上行 2.10 Mbps），
   已写入路由器配置（enabled=1）。
   - 上行 E2E 补验：双方向同跑，自身 ↑1.00（南京节点）/↓2.94 Mbps
     （苹果 CDN），精确等于各自 keep 上限。

### 21.2 2026-12-03 深夜：0.2.1（静置浸泡 + 陈旧状态修复）

用户定配置：idle=10 Mbps、keep 上下行 40 Mbps，静置观察数分钟。
路由器现以此配置**持续运行**（0.2.1，commit 907ffa6）。

- **浸泡实测**（0.2.0 时 3 分钟 + 0.2.1 重启后 2.5 分钟）：下行稳定
  40.00 Mbps（应用层）/40.7-40.9（内核口径），苹果 CDN 单连接零轮换，
  150s 拉 788 MiB；期间家里设备两次零星用网（~4 Mbps）→ 引擎让行→
  冷却→回保持，循环健康；系统 77% idle（daemon 约 1.4-2 线程忙）。
- **上行不跑**（预判命中）：可用性门槛 = ≥keep，南京节点 2.1 Mbps <
  40 → 被过滤。要上行跑：要么 keep_up 调回 ≤2，要么改门槛语义
  （如 ≥25% keep + 绝对下限）。待用户拍板，未改。
- **0.2.1 修复**：让行/重载后 status 的"当前源"残留旧会话数据，
  stopStreams 现在清空 streamStatus（yield 测试加了回归断言）。
- **CPU 天花板备注**：40 Mbps 纯 HTTP ≈ 1.5-2 线程；HTTPS 源或 80 Mbps
  目标会明显吃满 MT7621。keep 建议留在这个量级以内。

### 21.3 2026-12-03 夜：0.3.0（时间段生效 + 日/周/月/总流量统计）

`2331aa8`，路由器已装 0.3.0（生产配置不变：enabled=1、idle=10、
keep 40/40、无窗口，苹果 CDN 下行持续 40 Mbps）。

- **时间段**：`window_enabled/start/end`（分钟数，跨午夜支持，起止
  相等=全天）。窗口外新状态 `paused`，零流量零探测。实机验证：
  窗口 1393-0013 时 self_rx 6 秒零字节；窗口盖住当前时刻后完整走
  watch→probe→active 回到 40 Mbps。
- **统计**：internal/stats 四桶（日/周/月/总），内存累积、日界滚动
  （Snapshot 也滚，避免"今日"显示昨日数据）、30 分钟节流 + 关停原子
  落盘 `/etc/netalive/stats.json`，重启回读验证通过（3.96 GiB 跨
  重启保留）。CLI status 四行 + LuCI 面板四行。
- **时区坑**：Go 静态二进制在无系统 zoneinfo 的 OpenWrt 上会退回
  UTC——`TZ=Asia/Shanghai`（procd env）+ `_ "time/tzdata"` 导入
  （照抄 ruijie-auth）双保险解决；CLI/LuCI 不自行判断时区，读
  daemon 写的 `window.in_window`。
- 遗留更新：40 Mbps 门槛下上行源（南京 2.1 Mbps）依旧被过滤（用户
  已知情，三个选项待拍板）；多架构出包仍未做。

### 21.4 2026-12-03 23:15：netalive 0.3.1（时间段与认证器暂停互补）

`6a0ad89`。用户要求把 netalive 的时间段设成认证器校园网暂停时段的
互补。路由器实测：`ruijie-auth.main.quiet_start='0'`、
`quiet_end='360'`（00:00-06:00，`quiet_window` 未显式写=默认开启），
故 netalive 时间段 = **06:00-24:00**（`window_start=360`、
`window_end=1440`、`window_enabled=1`），已写入路由器。

- 新增 `netalive window` 子命令：`--from-auth` 读认证器 UCI 算互补、
  `--start/--end` 手工、`--disable` 全天。互补数学在
  `config.ComplementWindow`（含"认证器不暂停→全天"、"暂停覆盖全天→
  拒绝"两个边界）。
- 顺带把窗口时间从裸分钟改成 HH:MM（`config.FormatClock`，1440 显示
  24:00），引擎消息与 CLI 同步。
- 实机验证：互补区间下 23:14 在内正常 40 Mbps；临时设窗口为
  00:00-06:00（暂停段本身）→ 进 paused、self_rx 五秒零增长；随后
  `--from-auth` 恢复。
- 注意：认证器静默窗口若改动，需重跑 `netalive window --from-auth`
  （或改 LuCI 表单），两者不会自动联动。

### 21.5 2026-12-04 00:35：netalive 0.3.2（LuCI 状态面板全 "-" 修复）

用户反馈运行状态页所有格子都是 `-`。根因：settings.js 用
`fs.read('/var/run/netalive/status.json')`，而 rpcd 匹配 ACL 前解析软链，
`/var/run` → `/tmp/run`，ACL 里写的 `/var/run/...` 匹配不上 → 每次 poll 被拒
→ `.catch` 静默 → 全是初始 `-`。

修复（`e097498`）：面板改走 `fs.exec('/usr/sbin/netalive',['status','--json'])`
（= ruijie-auth 的做法），删掉死的 file-read ACL 项；poll 失败在"消息"行显式
报错；数值格式化不再用 `String.prototype.format`（LuCI 的 printf 子集版本
差异会让 `%.2f` 原样输出），改为显式拼接。

验证手段（没有 LuCI 密码，无法点浏览器）：**Node 桩环境跑真实视图模块**——
用 Function 包装加载 settings.js（它有顶层 `return`，CJS 拿不到导出），
stub `view/form/fs/poll/uci/ui/E/_`，喂真实 status.json，断言每个 cell
文本。结果：`na-state` 暂停态、`na-week` 20.78 GiB、`na-totals` 10 会话 4 让行
全部正确，仅 `na-down/up/warn` 因暂停态无流、无告警而为 `-`。
脚本在 `%TEMP%\panel_harness.js`（未入库）。这个手法可复用于任何 LuCI 视图。

### 21.6 2026-12-04 01:30：netalive 0.4.0（上行源扩容 + 速率语义修正）

用户要"更多上行源"，并明确：**keep 只是限速上限，跑不满只要不太离谱（如
1 Mbps）就该用**。原实现要求"实测 ≥ keep"，keep 40/10 时几乎筛掉所有公共
上行源——语义错了，已修。

- `probe_min`（默认 0.5 Mbps）取代"≥ keep"作为死源门槛；keep 明确为上限。
- `probe.All` 加并发池（Options.Concurrency）；engine 探测 4 并发、2s、
  单源上限 10 Mbps（避免 keep 40 时 4×80 Mbps 打满链路）。
- `nodes` 导入默认合并 CN/telecom/unicom/mobile 四表并去重，DNS 与探测都
  并行（6），整池 ~30s；`--csv` 可传逗号分隔列表，`--probe 0` = 全量。
- 本机实测 322 个 speedtest.cn 端点：**119 个接收 ≥1 MiB**（原 CN.csv 只挑出
  1 个）。`http_code=000` 但 `size_upload>0` 属正常——这类服务器读完 body
  才回包，长连接灌流正合适。
- 路由器已写入 9 个上行源（南京 + 华数杭州/电信杭州/宁波/成都×2/重庆广电/
  联通天津/北京），`sources_ok.up=9`。
- VM 端到端验证（有外网）：keep=10 时华数节点跑满 10 Mbps；keep=50 时同一
  节点以自身 29.5 Mbps 稳定跑、不轮换不让行 —— 证明"小于等于即可"。
- 遗留：R3G 在 00:00-06:00 认证暂停段无外网，**校园线路上的 9 个源尚未实
  测**；06:00 认证恢复后首次激活会自动探测排序，可用 `netalive nodes` 复挑。

### 21.7 2026-12-04 08:30：netalive 0.4.2（无限重试 + 指数退避 + 方向隔离）

用户要求：失败（源耗尽/连接失败）**无限重试，指数退避至多 64 秒**

- `backoffFor(attempt)`：2/4/8/16/32/64/64…，`backoff_base`/`backoff_max`
  可配（默认 2/64s）；成功即归零；**无次数上限**。
- 方向级隔离：某方向 runner 全死只退役该方向，另一方向继续出流；退役方向
  按阶梯单独重探测（`handleRepair`/`startRepair`），恢复自动接回。
- 补掉一个真实缺口：**主探测阶段就没拿到可用源的方向**原先不建 runner、
  也就不会进重试队列（实测时上行必定如此），现在在 `startActive` 里给它
  预置重试计划。
- 状态消息会带 `；up 方向重试中(Ns 后)` 提示。
- 实机验证：必死源下阶梯 2→4→8→16→32→64→64 持续爬升，期间下行 50 Mbps
  不受影响；恢复真实源后 64s 内自动接回（上行 5.85 Mbps）。
- 现场观察：南京节点约每 60 秒断一次、2s 后重连成功 —— 这类 speedtest
  节点不稳定是常态，方向级重试正好兜住。

教训：VM 归档同步时 `tar -C` 目标目录写错会多套一层 `netalive/`，导致测试
跑的是旧代码（表现：测试报的是上一版的行号和文案）。同步后先看一眼报错行
号是否对得上。

### 21.8 2026-12-04 12:40：巡检发现重启与时钟偏移（环境问题，非插件 bug）

巡检第 2 轮（12:22）发现 router **重启过两次**（约 11:50、12:32），第二次重启前
用户态服务（dropbear/uhttpd）卡死约 3 分钟：ICMP 通、TCP SYN 无应答。判断为
看门狗复位（/dev/watchdog 存在，procd 喂狗）。取证受限：无 pstore/ramoops，
日志随重启清空；已挂 `logread -f` 持续抓取（本机 `%TEMP%\router-watch-*.log`），
下次复现可取前因。

已排除的方向（实测）：

- **不是内存**：free 时 available 40-60 MB，无 OOM 记录。
- **不是 conntrack**：747/31744。
- **不是 netalive 打爆 ua3f**：4 秒采样，UA3F 队列字节 Δ=0.42 MB，netalive 自身
  下行 Δ=27 MB，比值 0.02 —— **本机产生的流量不走 ua3f 的 NFQUEUE**（其规则只
  匹配转发流量）。ua3f 57% CPU 来自其他设备的 ~50 Mbps 转发。
- CPU 构成：ua3f 57%、netalive 18%（50 Mbps 下行）、nlbwmon 2%、load ~6/4 核。

**时钟修复（已落地）**：路由器时钟慢 27 分钟，导致统计日界与窗口判定偏移。
根因两条：dnsmasq 的 rebind 保护拦截 `ntp.cloud.aliyuncs.com`（解析到
100.64/10 CGNAT 地址）；且该地址本身不可达（`ntpd -q` 报 Alarm clock）。
处置：`dhcp.@dnsmasq[0].rebind_domain` 加入三个 NTP 域名；`system.ntp.server`
改为 `ntp.aliyun.com`（首选，实测可校准，offset +1615s）、清华、阿里云。

另修：`scripts/health.sh` 上下行映射写反（self_tx=上行、self_rx=下行），
此前 self 恒 0 而未暴露（`cf59054`）。

### 21.9 巡检判据校准（12:53）：流量真实性检查的正确做法

巡检里的 "wan_rx ≈ other_rx + self_rx" 一开始频繁误报（6.6%、8.9%），根因是
**两侧采样窗口不对称**，不是漏计：

- `nft -j list table inet netalive` 在负载下要几百毫秒到 1 秒，`sysfs` 读是瞬时。
  先读 A 再读 B、末尾再读 B 再读 A，两个窗口错开 2ε；50 Mbps 下 ε=1.4s 就是
  ~17 MB 的假差。
- netdev 计 L2 帧（含以太头），nft 计 IP 层，本身还有 ~1–3% 结构性差异。

**正确做法（已验证）**：用**速率**比较，各自量自己的时间窗（/proc/uptime 取毫秒）：

```
t0; b1=netdev; t1; a1=nft; t2; sleep 30; t3; a2=nft; t4; b2=netdev; t5
rate_netdev = (b2-b1)*8/(t5-t0)   rate_nft = (a2-a1)*8/(t4-t1)
```

实测 12:53：netdev 52.86 Mbps / nft 55.44 Mbps，差 4.88% → 一致。容差取 **10%**。

更强的语义判据（不依赖采样）：暂停态或空闲态下 self 恒 0 而 other 正常增长；
保持态下 self≈keep 而 other 只剩 0.0x Mbps 量级 —— 两条都反复验证过。

另：12:36 第三次重启后系统已稳定（12:53 巡检 uptime 728s、PID 6982 未变），
三次重启间隔 42min→4min→此后 17min+ 无重启，尚无定论；`logread -f` 捕获在跑。

### 21.10 2026-12-04 15:40：CPU 归因与 UA3F 绕过（0.4.5，最大单点优化）

用户问"CPU 为什么这么高、是不是流量生成器的问题"。用 `/proc/<pid>/stat` 的
utime+stime 增量做 20 秒 A/B 对照（`top` 的瞬时值不可信）：

| | netalive | ua3f |
|---|---|---|
| netalive 保持中（下行 50.7 Mbps） | 0.87 核 | **2.56 核** |
| netalive 关闭 | 0.02 核 | **0.07 核** |

**是我们的流量在走 UA3F。** 根因：ua3f 在 `table inet UA3F / chain POSTROUTING`
用 `ct state established … queue to 10201` 收走所有本机发出的 TCP 流量，并逐包
按 HTTP 解析——上传是永不停歇的 chunked POST 二进制流，解析代价 2.5 核。
实测队列增量 8.04 MB ≈ 上行 8.21 MB（98%）。

修法：netalive 的 socket 已带 `SO_MARK 0x4e41`（记账用），在 ua3f 链首插一条
`meta mark 0x4e41 return` 即可跳过用户态。效果：

- ua3f：单核 256% → 5~8%
- 整机真实利用率（排除 idle）→ **15%**
- **load average 6.5 → 1.4~1.9**
- 其他设备的 UA 改写不受影响（只跳过带 0x4e41 的包）

落点：`files/usr/sbin/netalive-ua3f-bypass`（幂等）+ `files/etc/uci-defaults/
91-netalive-ua3f-bypass`（crontab 每 2 分钟守卫，因 ua3f 重启会重建表）+ init
启动后补装。ipk 已装到路由器，crontab 行数与规则数均为 1。

**教训**：早先我用"nft queue 规则字节数 / self_rx"判断"未经过 ua3f"，
得 0.02 比值，结论错误——因为下载是 input 方向不过 POSTROUTING，真正被收的是
上传；必须用 `/proc/<pid>/stat` 做 A/B 才能定性。

### 21.11 巡检判据再修正（17:10）：计费复核必须按方向配对

上一版复核脚本把**四个计数器全部相加**去比 netdev 的 rx。上行跑满 8 Mbps 时，
那 8 Mbps 被算进"下行应有的字节"，于是报出 23.9% 的假差。正确做法：

```
netdev_rx ≈ nft(self_rx + other_rx)     # 下行
netdev_tx ≈ nft(self_tx + other_tx)     # 上行
```

修正后实测：netdev 52.92 / nft 51.15 Mbps，差 **3.34%** → 一致。

三次踩坑汇总（都是我的检查脚本，不是产品）：
1. 采样窗口不对称（nft 读慢）→ 改速率比较；
2. 用 4 秒窗口 + 50 Mbps 流量 → 改 ≥10 秒；
3. 混方向相加 → 改按方向配对。

## 22. 2026-12-06 R4A 0.13.1：内置 ZeroTier + 自写 LuCI

- 官方 24.10.8 只有 `zerotier` 守护进程，**没有任何
  `luci-app-zerotier`**（base/packages/luci/routing/telephony 全查过）。
  本仓库新增 `openwrt/luci-app-zerotier/` 与
  `scripts/build-ipk-zerotier.sh`；`build-target.sh` 在
  `EXTRA_PACKAGES` 含 `zerotier` 时自动打入镜像。
- 身份持久化不要用 keep.d：init 启动先 `rm -rf /var/lib/zerotier-one`，
  再把 uci 的 `zerotier.global.secret` 写回；secret 已 commit 到
  conffile，升级后 Node ID 不变。R3G defaults 里原来的 keep.d 规则已删。
- 修 `fw-autodetect`：补 `sqm.lan` 段声明；速率 Mbit→kbit（×950）。
- 修 `build-target.sh`：`make clean` 会删 IB `dl/`，改为只清 `tmp/`。
- 产物 0.13.2：12,977,250 B，239 包，shasum `d1ca8a41…`；
  0.13.1 为 `84e6a68…`（已入 Backup）。check-image 8 项 PASS。
  工具包与 checksums 已更新。
- 菜单：0.13.1 在“服务 → ZeroTier”；0.13.2 改到
  `admin/vpn/zerotier`（LuCI 自带 `admin/vpn` 分组，空时隐藏）。
  LuCI 菜单树按登录会话缓存，改 menu.d 后必须注销重登才刷新。
- 现场 R4A 保留配置刷入成功；节点 ID `162dcb1541` 加入
  `a581878f7d17481a`（ZhangNet），已在 Central 授权，状态 `OK`，
  地址 `10.90.5.135/24`（接口 `ztfl6jbr3h`，5 个直连 peer）。
  刷 0.13.2 后节点 ID 与地址不变，验证了 uci secret 的跨升级保留。
- 站点互访（2026-12-06）：R4A 新增防火墙 zone `zt`（device `zt+`，
  input/output/forward ACCEPT、无 masq）与 lan↔zt 双向 forwarding，
  源码固化在 `boards/common/etc/uci-defaults/zzz-zt-zone`；并修回
  `allowManaged=1 / allowGlobal=0 / allowDefault=0 / allowDNS=0`
  （之前被改成 global/default=1）。R3G（节点 `ecb7b7fc86`，ZT
  `10.90.5.142/24`）已同样配置 zone，并用 `/etc/rc.local` 固化
  `10.0.0.0/24 via 10.90.5.135`；R4A 侧为 `10.0.1.0/24 via
  10.90.5.142`。实测双方向通（R4A→10.0.1.1 HTTP 200；R3G→10.0.0.101
  5/5），RTT 约 400ms，两端 peer 均为 RELAY（校园网 UDP 打洞失败）。
  两端 `config_path=/etc/zerotier` 的部署由 defaults 写
  `/lib/upgrade/keep.d/zerotier-config` 保留。
- overlay 从 3.0MB 降到 2.1MB（可用 1.8MB）：`rootfs_data` 是 rootfs
  分区尾部剩余空间，镜像变大就等比缩小，不是固定 3MiB。
- 细节见 `docs/FIRMWARE_INVENTORY.md` E.8。
- 下一步：R3G 完整版按 24.10.8 重编 0.14.0（待真实校园验证）；
  R4A 待授权后验证 ZT 地址与远程访问。

## 23. 2026-12-06 C 插件收尾（ruijie-auth / netalive）

- **ruijie-auth C 0.15.0-c1** 已完成并验收：协议 964/964、单测 193/0，
  CLI/status/log/profile 输出与 Go 逐字节一致；静态 969,496 B，ipk
  583,194 B，sha256 `0233f435…`；R4A 直跑验证，服务保持 disabled。
  详见 `docs/FIRMWARE_INVENTORY.md` E.9。
- **netalive C 0.5.0-c1** 已完成：12 个 C 源，nft 规则与 Go 逐行一致，
  UCI/状态机/status JSON 1:1；修正 probe 配置快照、重载/暂停不 abort
  repair、DNS 先查 `/etc/hosts`；主机两套测试全过。strip 后二进制
  112,168 B，ipk 62,060 B，sha256
  `f757986a8f911962633c49209f3f41d6b052a86a6c08f453011daaffd81b0512`，
  Depends 含 `libcurl4` 与 `libgcc1`。
- R4A 实测（测后清空）：下行 52.85 Mbps / 上行 10.56 Mbps（keep
  50/10），峰值 RSS 2.8/3.8 MB，MemAvailable≥24 MB，SIGTERM 后 nft
  表删除；包/配置/进程/LuCI 全部还原。
- 工具包已同步：R4A `MiR4A_V1_Openwrt_netalive_0.5.0-c1.ipk`、R3G
  `MiR3G_V1_Openwrt_netalive_0.5.0-c1.ipk`；镜像仍内置 Go 版，两者
  均可用 ipk 直装替换。
- 继承自 Go 的已知行为：probe 的 `BytesPerSec` 实际收到 bit/s，探测
  速率约 2×keep×8；按要求 1:1 保留，未单方面修正。
- 提交：`dbf9256`、`7944184`、`0f98f14`、`d18c763`。R3G 刷机仍暂停。

## 24. 2026-12-06 R3G 刷入 0.14.0（24.10.8）

- 14:43 通过 FRP 执行 sysupgrade。镜像放在 USB，用 `mount --bind
  /mnt/usbdata /tmp/imgmnt` 让路径落在 `/tmp/*`，绕过 sysupgrade 把
  70.9MB 镜像复制进 tmpfs 的 OOM 路径；`setsid` 分离，隧道断开不影响。
- 14:45 以 24.10.8 r29233 启动。保留成功：`/etc/natfrp/`（FRP 54473
  自动恢复）、ZeroTier 节点 `ecb7b7fc86` / `10.90.5.142/24`、
  `/etc/config/*`、`/etc/zerotier/*`、`/etc/rc.local`。
  overlay 41.0MB，可用 35.5MB。
- 升级日志尾部的 `ubus call system sysupgrade ... Connection failed`
  是重启时连接被切断的正常现象，卷已重建、系统已切换。
- **缺陷 1（已修未刷）**：/mnt 在镜像里是空的，升级后 `/mnt/usbdata`
  不存在，fstab 挂载静默失败。已加 `zz-fstab-mountpoints`（首启按
  fstab 段创建 target，commit `f9406ad`），并给 R3G 包集补
  `block-mount`（`66aa8b8`）——0.14.0 镜像本身没带 block-mount，
  fstab 配置实际未生效，自定义 hotplug 会挂到 `/mnt/usb-sda1`。
  现场已手动 `mkdir -p /mnt/usbdata && mount /dev/sda1`，目录在
  overlay 上，重启后仍存在。
- **缺陷 2（待处理）**：R3G 重启后 ZT 两端互见但均为 RELAY，ping
  10.90.5.135/142 不通；R4A 的 `10.0.1.0/24` 路由也消失（rc.local
  只在开机时执行一次，ZT 接口重建后不会补）。R4A 处于只读巡检窗口，
  未重启其 ZT/未加路由；16:00 后重启 R4A zerotier 并恢复路由，再
  验证双向。长期方案：给 zt 接口加 hotplug 路由恢复，或改用 ZeroTier
  managed route，避免硬编码。
- 0.14.0 未重新刷入修复；下次构建会带上述两个修复。

## 25. 2026-12-06 R4A 稳定性巡检（09:27–15:39）

- 25 个样本，0 次 down、0 次重启（boot_id `74be7ff9…` 全程不变），
  uptime 4.9h → 11.1h；评级：稳定。
- load1 均值 0.20 / 峰值 0.90；MemAvailable 最低 15.2MB；overlay
  余量最低 1392KB（15:26 临时装 OpenVPN/miniupnpc/natpmpc 后；此前
  约 1.8MB）。conntrack 峰值 4798/15360；WiFi 客户端 2–31；
  ZeroTier 全程 ONLINE/OK，直连 peer 3–5；WAN 丢包 0，RTT 均值
  26.5ms、峰值 34.7ms。
- kerr=1（12:41 诊断用 curl 的 OOM，非守护进程）；logerr_sig 峰值
  18，来源为 nlbwmon 的已知缓冲问题（commit 7034239，已修未刷）与
  15:26 OpenVPN 隧道重启的瞬时重连，不是新缺陷。
- 0.13.3 已构建：12,977,250 B，sha256
  `9958c085eef5c82bdd7d75e1dd6a8d0896c9136d11751abfb380fe7d19d2fd98`；
  但按当晚新增的插件红线，该镜像仍含 ZeroTier，需按
  `docs/FIRMWARE_PLUGIN_POLICY.md` 重编（0.13.4）。
- 待刷入：91-nlbwmon.conf、zzz-zt-zone、zz-fstab-mountpoints、
  block-mount（R3G），以及移除 ZeroTier / natfrp 的包清单。

## 26. 2026-12-06 R4A 刷入 0.13.4 与 VPN 现状

- 16:48 刷入 0.13.4（12,059,746 B，sha256
  `65da9b5c…`），保留配置；91-nlbwmon.conf 已在，manifest 无 ZeroTier。
  overlay 3.0MB，装完 ZeroTier/OpenGNB/OpenVPN 后约 1.0MB 可用。
- ZeroTier 按用户要求保留：重装 `zerotier` + `luci-app-zerotier`，
  节点 `162dcb1541` / `10.90.5.135/24` 身份不变，网络 OK；但其公网
  中继仍不可用（0–5% 成功率）。
- OpenGNB 1.6.9 已打成 ipk（164KB，LuCI 在 **VPN → OpenGNB**，中文），
  R4A 节点 1001/10.1.0.1，R3G 节点 1002/10.1.0.2。公共 index 节点
  只有 ICMP 可达、UDP 9001 无响应，P2P 未能建立；需要自建 index/
  forward 节点或可用的公共 index。
- WireGuard 两端已配置并由 `wg-p2p` init 持久化：R4A 枢纽
  `10.90.7.1/24:51820`，R3G `10.90.7.2/24` endpoint
  `183.253.0.237:51820`。R4A 有公网 IPv4，但上游 192.168.1.1 没有
  UDP 51820 映射，握手 0 字节返回；需要用户在上游路由器加一条
  UDP 51820 → 192.168.1.2 的转发。公网 IP 会变，长期需 DDNS。
- 为保证当前可用，R4A 已恢复 OpenVPN-over-FRP 临时通道（tun0
  10.90.6.2，经 R3G 的 OpenVPN 服务端），双向 10.0.1.1 / 10.0.0.1
  各 4/4、约 50ms、HTTP 200。FRP 仅临时。
- R3G 0.15.0（无 ZeroTier/natfrp、含 block-mount/fstab 修复）构建
  仍受 VM 到镜像源下载不稳影响，待重试。

## 27. 2026-12-06 R3G 0.15.0 刷入与认证测试

- 0.15.0：55,420,026 B，sha256
  `db9136fbeca1f72e03f4604547012a55f424b38bef18bcd8ebe72aef1eecd19c`；
  manifest 内置 openvpn-mbedtls 2.6.23、opengnb 1.6.9、n2n 3.1.1、
  ruijie-auth 0.15.0-c1、netalive 0.5.0-c1，ZeroTier/natfrp 计数 0。
- natfrp 不内置；刷前把二进制压缩放到 `/etc/custom-packages/`，
  `install.sh` 首启恢复并启动，FRP 54473 成功回来（验证了该机制）。
- 认证测试：C 版客户端在 `phy0-sta0`（HXXY-WiFi）上找不到 802.1X
  服务器（网络在线时暂停）。改 `device=wan` 后，`dhcp_mode=before`
  释放/续租有线 DHCP 失败，导致有线默认路由丢失、FRP 掉线；设备
  仍在 LAN 上，但远程不可达。
- 恢复（本地 LAN）：停认证 → `device=auto`/`dhcp_mode=none` →
  `ifup wan` → natfrp 自动重连。之后若要再测有线认证，用
  `device=wan` + `dhcp_mode=none`，避免再踢掉租约。
- R4A 0.13.5：10,355,810 B，sha256 `f6ac1549…`，内置 C 认证/保活 +
  OpenVPN/OpenGNB/N2N，未刷入；工具包已更新。

## 28. 2026-12-06 C 认证器致命缺陷定位与修复（0.15.0-c2）

- 症状：R3G 上 C 版永远"未找到认证服务器"，Go 版同配置秒过。
- 取证：用 transport.c 编了 60 行 sniffer 放到 R3G——交换机每 3s 发
  Request/Identity + MD5 Challenge 到本机 MAC，socket 层收到，但
  daemon 全部丢弃。加 DBG 后确认 drop parse len=60。
- 根因：`try_parse_eap` 返回 0=成功/-1=失败，而两个调用点沿用了 Go
  的 `if (!ok)` 语义写成 `if (!try_parse_eap(...))`，把解析成功的帧
  当失败丢弃。vectorcheck 用 rc==0 判断所以向量测试 964/964 全过，
  没暴露这个反转。
- 修复（commit `511cfef`）：两处调用改为 `!= 0`；同批提交
  `74e1c29`（md5_restart 尊重 logoff_first=0，避免重试时把端口注销；
  默认配置 enabled=1，空账号池时 daemon 报"没有可用账号"不发包）。
- 0.15.0-c2 ipk（583,064 B，sha256
  `7e495ce56affa451176be4e201fb652cb09911627c7ddf692d002eec0df58491`）
  已在 R3G 实测：EAP-MD5 认证成功"欢迎使用厦门华厦学院网络"，外网
  HTTP 200，FRP 自动恢复；两个工具包均已收录。
- 经验：Go→C 移植中 `ok` 布尔 ↔ `0/errno` 约定的反转是高危模式，
  后续移植要用"返回值即布尔"或统一 `!= 0` 风格并补调用点级测试。
- 0.15.1（R3G）/0.13.6（R4A）镜像在 VM 用 c2 重编中；已刷的 0.15.0
  内嵌 c1（有 bug），但设备已用 c2 ipk 覆盖，重刷可选。

## 29. 2026-12-06 C 插件压力测试（R3G 实机）

### 认证器：5 项全过，无新缺陷

| 项 | 方法 | 结果 |
|---|---|---|
| 快速重启 | 20×（2s 间隔）+ 30× 连续 | 始终单进程、每次认证成功 |
| 接口抖动 | ifdown/ifup wan（含 1 次快速重连） | 自动恢复认证，HTTP 200 |
| 控制面轰炸 | 10×(reload+auth+status) 并发 | 无崩溃；并发 auth 引发服务器 EAP-Failure，客户端自动重试恢复（服务端拒绝，行为正确） |
| pause/resume | 5 轮 | 每轮 resume 均重新认证成功 |
| 并发状态读 | 50× `status --json` 并发 | JSON 全合法；RSS 968KB、14 fd 稳定 |

### 保活器：发现并修复 2 个致命缺陷

- **Bug A：`stop_streams` 不传播 cancel（commit `e50c90e`）**。只设
  `e->active_cancel`，而 runner 只看 `r->cancel`；每次让行/重载/暂停都
  泄漏一个 detached runner 继续发流并访问已释放配置。
- **Bug B：`runner_free` 二次 join（commit `e50c90e`）**。`runner_join`
  成功路径已 reap，`runner_free` 又 join 一次；musl 下对已回收线程
  join 是 UAF，正是 `do_page_fault` 三次崩溃地址低 12 位恒为 `d9c`
  的原因。修复：记录 `joined` 标志，最多 join 一次。
- 定位手段：用仓库 `transport.c` 交叉编译 60 行 EAPOL sniffer；给
  netalive 打 DBG 输出确认丢弃点；-O0/-O2 对比缩小到让行路径。
- 另修：ipk 构建未把版本传进 `NA_VERSION`（commit `3bb4400`），镜像
  默认版本升到 `0.5.0-c2`（commit `1eaf060`）。
- 修复后复验：两次真实"让行→冷却→监测→探测→保持"完整循环，单进程、
  零新增 SEGV；6 轮让行+热重载后 RSS 2396→2404KB、线程 1→1、
  fd 3→3、PID 不变。
- 交付：`netalive_0.5.0-c2_mipsel_24kc.ipk`（62,051 B，sha256
  `542f36c9fbbffc343fd52525f8556ee7286fc714f31d91aa96d8fa729d9d7ea2`）；
  镜像 `0.15.2`（R3G，sha256 `f137f04e…`）、`0.13.7`（R4A，sha256
  `cf849466…`）均内置 c2。
- 环境注意：R3G 无 `pkill`，用 `/proc` 扫描 cmdline 精确匹配杀进程；
  `pgrep -f` 会匹配到自己的 shell 命令行，导致误判孤儿进程。

## 30. 2026-12-07 R3G 刷入 0.15.2（压测修复版）

- 00:30 经 LAN 刷入（FRP 因校园网凌晨断网离线，宿主机在
  10.0.1.x 直连）。镜像 USB + bind mount，setsid 分离；00:33 以
  新 boot_id `d80ee517…` 启动。
- 验收：ruijie-auth 0.15.0-c2、netalive 0.5.0-c2、OpenGNB/N2N/
  OpenVPN 内置，ZeroTier/natfrp 计数 0；`/etc/ruijie-auth/`（账号、
  profiles、servers.json）、`/etc/netalive/stats.json`、`/etc/natfrp/`
  全部保留；natfrp 二进制由 custom-packages 首启自动恢复并运行；
  USB 自动挂载（fstab 修复生效）。
- **发现：保留配置升级时 ruijie-auth 的 `enabled`/`device` 回退为
  镜像默认（0/auto），账号数据完整**。根因：VM `~/rc/files` 里的
  默认配置是 74e1c29 之前的旧拷贝（enabled=0）被烘进镜像；已把
  修正后的默认（enabled=1）同步到 VM，后续镜像默认即启用。
  刷机后已手动恢复 enabled=1/device=wan。此现象需在下次升级时
  复核：若 conffile 保留仍不稳，考虑给镜像内插件补 keep.d。
- 凌晨 00:34 守护进程在 wan 上寻服务器；校园网此时段拒绝认证
  （"不在认证时段内"），守护进程按设计暂停/重试，白天窗口开放后
  自动认证，natfrp 随之外网恢复后自动重连。
- 教训：镜像默认配置改动后必须重新同步 VM 的 `~/rc/files`，
  增量同步只传了 scripts/sources 会留下旧默认。

## 31. 2026-12-07 固件通用性审计（去除部署专用内容）

### R3G 设备侧（仅本机，不改固件）

- `wwan-watchdog.sh` 改为激进重连：`interval=1`（发现断开 1 秒内
  重连）、`quiet_active()` 恒返回 1（不再因认证静默窗口放慢到
  60s）、`log()` 改为 `:`（完全静默）、`enabled=1`。
  备份 `/etc/wwan-watchdog.sh.bak-aggressive`。验证：单实例运行、
  interval=1、5 秒内 logread 中 wwan-watchdog 记录 0 → 0。

### 固件侧移除（commit `03eee2a`）

| 移除项 | 原因 |
|---|---|
| `etc/wwan-watchdog.sh`、`etc/init.d/wwan-watchdog`、`etc/config/wwan-watchdog` | STA 上行保活属具体部署，不进通用固件；auth ipk 也不再携带 |
| `https-dns-proxy` 的 `resolver_url`（个人化 DoH 端点） | 部署专用；镜像改为不带上游，由 LuCI 选择 |
| `zzz-zt-zone`（ZeroTier 防火墙 glue） | 固件已禁 ZeroTier；`build-target.sh` 改为遇到 zerotier 直接报错退出 |
| `build-ipk-netalive-c.sh` 的 `ASSETS=$ROOT/netalive/files` | 归档后路径失效；资产移到 `openwrt/netalive-c/files/` |

审计其余项均通用：无硬编码 IP/网段/MAC/SSID，认证默认配置无学校
字段（school_code/profile_name/service_name 均未预置），netalive
默认 `enabled=0` 且全部测速源 `enabled=0`，watchcat 的 pinghosts
留空由 fw-autodetect 推导。

**构建缓存坑**：镜像构建会复用 `build/ipk-c/*.ipk`；改动 ipk 内容
后必须删除缓存 ipk 再编，否则旧包（含已移除文件）会被烘进 rootfs。
本次先因此把 watchdog 带进 0.15.3 首版，删缓存重建后确认
rootfs 无 watchdog、无 zt-zone、无 DoH 泄露。

### 干净镜像

| 镜像 | 大小 | SHA256 |
|---|---|---|
| R3G `0.15.3` | 55,420,026 | `3fd9a78dc4fd79b879a1214d1cf3535c4703650f207af068d2c75e9869026f43` |
| R4A `0.13.8` | 10,355,810 | `e82a3b9bcb66242a4a95c09be9b67f22ce0a28a5f9490f3c1580a74f4fe48b9e` |

两者 manifest 中 `wwan-watchdog` 计数为 0，内置 C 认证 0.15.0-c2
与保活 0.5.0-c2。已交付工具包并通过 `sha256sum -c`。


## 32. 2026-12-07 发布前一致性复核与 0.15.5 / 0.13.11

发布前把两份镜像的 rootfs 与 `docs/FIRMWARE_INVENTORY.md` 逐项比对，
发现三类偏差：

- **无线解锁并未真正内置**。6.6.73 时代是用 `EXTRA_FILES` 覆盖
  `cfg80211.ko`；迁到 24.10.8 / 6.6.144 后只重打了独立 ipk，
  0.14.0–0.15.4 / 0.13.x 镜像里一直是官方模块
  （393,300 B，`fe653c20…`），文档却写"内置"。
- R4A 精简层没有 `luci-app-commands`，清单 E6 误标 ✓。
- `luci-app-ruijie-auth` / `luci-app-netalive` 及其 zh-cn 打包在
  守护进程 ipk 内，manifest 不单列，审计脚本会误报缺失。

**修复**：解锁模块（391,956 B，md5 `05a8b5e9…`，vermagic
`6.6.144 SMP mod_unload MIPS32_R2 32BIT`，无 `__versions`）纳入
`openwrt/kmods/6.6.144/cfg80211.ko`；`build-image.sh` 与
`build-target.sh` 在 FILES 阶段叠加，`UNLOCK_CFG80211=0` 可关闭。
重编并解包验证：两份 rootfs 的 ko 均为 `05a8b5e9…`。

| 镜像 | 大小 | SHA256 |
|---|---|---|
| R3G `0.15.5` | 55,420,026 | `a900d63412fe5f8150775ace2243230d1bc0a8aa3e672aaee148bf5d46afbe0f` |
| R4A `0.13.11` | 10,355,810 | `b6865628e1b04a94e6f3a07a28112692d83fb84d10edf864f82dce8faebf164e` |

顺带修正 `build-target.sh` 的 `OWRT_VERSION` 默认值（24.10.0→24.10.8），
否则 manifest 取不到、BUILD_INFO 基线标错。`BUILD_INFO` 新增
"解锁模块"行。两份工具包顶层已切到 0.15.5 / 0.13.11，旧版移入
`Backup/firmware-0.15.4/`、`Backup/firmware-0.13.9/`；checksums
覆盖产物与归档（52 / 45 项，`sha256sum -c` 全过）。

## 33. 2026-12-07 R3G 刷入 0.15.5 与配置恢复

- **备份（刷前，01:36）**：设备 `/mnt/usbdata/backup-0.15.5/` +
  PC `MiR3G_V1-Openwrt/Backup/cfg-2026-12-07-pre0155/`。
  `etc.tar.gz` 38.8MB（sha256 `e7062181…`）、`overlay-upper.tar.gz`
  29.6MB（`5fa47dfa…`）、`opkg-installed.txt`（516）、
  `wwan-watchdog*`、`board.json`、刷前 boot_id `d80ee517…`。
  备份含账号/学校档案，仅本地保存。
- **刷写**：镜像经 LAN 上传 U 盘，设备上复核 sha256
  `a900d634…`；`sysupgrade -T` 通过；保留配置升级，USB bind mount
  到 `/tmp/imgmnt` 规避 tmpfs 复制；日志 `flash-0.15.5.log`。
- **结果**：新 boot_id `3b483ec9…`（两次重启后），rootfs
  `cfg80211.ko` = `05a8b5e9…`，516 包，overlay 33.4M/54.5M，
  natfrp 由 custom-packages 首启恢复并运行。
- **两个首启问题（已现场修复）**：
  1. `/etc/config/ruijie-auth` 被镜像默认覆盖成 `enabled=0/device=auto`
     （账号段保留）。其余 `/etc/config/*` 与数据目录逐文件比对全部
     一致。已从备份恢复 `enabled=1/device=wan`，`uci commit`；两次
     重启后保持。
  2. `/etc/rc.d/S95ruijie-auth`（以及 S99ruijie-disguise）在保留升级后
     消失，导致服务不自启；但用 7z 检查 0.15.5 镜像 rootfs，这些链接
     本来就在。已手动 `enable` 补链。两次重启验证
     ruijie-auth/netalive/wwan-watchdog/natfrp 四个进程均自启。
- **设备专用脚本**：`/etc/wwan-watchdog.sh`、init、config、rc.d 从
  备份恢复；`log(){ :; }`、`quiet_active(){ return 1; }`、
  `interval=1`，单实例运行，`logread` 计数 0。
- **DoH**：设备配置里的个人端点 `d9203887.6.00p.net` 保留
  （`force_dns=0`），属设备配置而非固件内置。
- 认证在 01:50 处于“重试中/未找到认证服务器”，与校园网凌晨策略
  一致，非固件问题。

## 34. 2026-12-07 C 插件全功能验证与 c3 修复

- **范围**：R3G（10.0.1.1）上的 `ruijie-auth 0.15.0-c2` 与
  `netalive 0.5.0-c2`，逐 CLI 子命令、配置增删改、LuCI 每页/每按钮
  等价命令、启停/自启/nft 生命周期、50 并发与资源采样。配置测试前
  备份到设备 `/tmp/verify-baseline/`，每轮按 md5 精确还原；证据在
  `logs/verify-2026-12-07/`（不入库）。
- **正常项**：认证 EAP-MD5 在线；selftest 6/6；pause/resume/logoff/
  auth/reload、账号/档案/服务器/探测缓存/MAC 增删改、服务启停与
  `S95/S96` 自启；netalive watch→probe→active（5/1 Mbps 实测
  5.00/1.00）、让行（其他流量出现后 ≤2s 进 cooldown，yields+1）、
  节点池导入、window 三条命令、nft 表启停建删、50×并发 status
  全部合法、dmesg 零故障。
- **缺陷 1（netalive，移植回归）**：窗口/状态时间/日周统计按 UTC。
  设备无 tzdata，`TZ=Asia/Shanghai` 无法解析，C 版直接用
  `localtime_r`；Go 版内嵌 tzdata。实测本地 12:00 时 status 显示
  04:00、`window.in_window=false`（应 true）。修复：`wall_localtime()`
  在 TZ 名无 zoneinfo 时解析 `/etc/TZ` 偏移（与 ruijie-auth 相同），
  覆盖 `wall_now_tm`、stats 日/周/月键与 `saved_at`。
- **缺陷 2（ruijie-auth 稳定性）**：`/etc/hotplug.d/iface/90-ruijie-auth`
  对所有非 LAN 的 ifup/ifdown 都 `reload`。本机 wwan 被
  wwan-watchdog 高频重连（每 20–30s），导致认证每 20–30s 重建一次
  （14h 内 success_count 1988，日志 1MB/小时）。因果验证：移走钩子
  75s，认证次数 208→208（0 次）；恢复钩子 45s 后 +6。修复：配置
  `device` 为固定列表时，仅当事件接口/设备在列表内才 reload。
  修复后 61s 内 wwan ifup +2、认证重认证 0。
- **缺陷 3（netalive 输入校验）**：`probe --direction sideways` 静默
  按双向执行；改为与 `nodes` 一致，报错 exit 2。
- **版本/产物**：`netalive 0.5.0-c3`（62,740 B，sha256
  `8fcd360e…`）、`ruijie-auth 0.15.0-c3`（548,541 B，sha256
  `c1bd5ab1…`），已装 R3G；镜像构建脚本默认版本同步为 c3。
  工具包顶层新增 c3 hotfix ipk，`checksums.txt` 54 项全过；0.15.5
  镜像本身仍内置 c2，下次构建才内置 c3。
- **注意**：c3 生效后 netalive 会按现有配置在 06:00–24:00 真实保持
  50/8 Mbps；此前因 UTC 缺陷实际只在本地 14:00–24:00 运行。流量
  消耗属配置行为，若需下调改 `keep_down/keep_up`。
- 报告：`docs/VERIFICATION_C_PLUGINS_R3G_2026-12-07.md`。

## 35. 2026-12-07 双镜像 0.15.6 / 0.13.12（内置 c3）

- **构建器**：OpenWrt 24.10.8 Image Builder（SHA256
  `cf96139bad371b4fb8b520599c3b245d71cb3a96992e0378950d2245eed8a689`）。
  `fetch-imagebuilder.sh` 原先只固定 24.10.0 的哈希，24.10.8 会校验失败；
  已按 VERSION 分版本映射（commit `b692bb7`）。
- **R3G 0.15.6**：55,389,306 B，SHA256
  `9785332581947684aae2bcc1e48e9e1959e0199ba5d312f1918282978bc732bf`，
  516 包；manifest 为 `ruijie-auth 0.15.0-c3` / `netalive 0.5.0-c3`；
  rootfs 内 `ruijie-auth` md5 `62caa948…`、`netalive` `fb1028c2…`、
  `90-ruijie-auth` `d095e6b7…`、`cfg80211.ko` `05a8b5e9…`。
- **R4A 0.13.12**：10,290,274 B，SHA256
  `9e58b5a12bf7fe9c880357d44bebaaf3f94c3e9538809a0517b2ff447d83dfa7`，
  241 包；BUILD_INFO 记录解锁模块 `05a8b5e9…`；rootfs 四个关键文件
  md5 与 R3G 相同。
- 工具包：`MiR3G_V1-Openwrt/` 与 `MiR4A_V1-Openwrt/` 顶层已切到
  0.15.6 / 0.13.12，旧版移入 `Backup/firmware-0.15.5/`、
  `Backup/firmware-0.13.11/`；两份均含 c2/c3 ipk（c2 供回滚），
  `checksums.txt` 分别 56/49 项全过。
- 构建坑：VM 工作副本必须先同步 `openwrt/files`、`openwrt/kmods`、
  `openwrt/scripts`（含 `packages/lite.txt`）。缺 `91-nlbwmon.conf`
  会中断 R4A；缺 `kmods/6.6.144/cfg80211.ko` 会静默产出官方模块
  （BUILD_INFO 会显示“无”），必须检查再发布。
- 发布：GitHub release `firmware-0.15.6`，资产含双镜像、双 manifest、
  c3 插件 ipk、OpenGNB/N2N、kmod-cfg80211、SHA256SUMS.txt。

## 36. 2026-12-07 R3G 本机 ZeroTier 恢复（设备侧）

- 固件策略不内置 ZeroTier，但 R3G 手工安装了 `zerotier 1.14.1-r3`
  及依赖 `libstdcpp6/libminiupnpc/libnatpmp1`。现有
  `/etc/config/zerotier` 未动：节点 `ecb7b7fc86`、网络
  `a581878f7d17481a`、地址 `10.90.5.142/24`。
- 状态：`zerotier-cli info` = ONLINE；`listnetworks` = OK；PC
  ping `10.90.5.142` 通。防火墙已有 `zt+ tun+` zone 和
  lan↔zerotier 转发，`ip_forward=1`。
- 持久化：`/etc/custom-packages/` 增 `zerotier.ipk.gz`、三个依赖
  ipk.gz 与 `luci-app-zerotier.ipk.gz`；`install.sh` 改为 natfrp /
  ZeroTier / LuCI 三个独立条件块，natfrp 先 `mv` 旧二进制再写入
  （避免运行中 ETXTBSY）；`keep.d/custom-packages` 保留该目录，
  sysupgrade 后自动恢复。
- LuCI：`luci-app-zerotier 1.0.0` 已安装，菜单
  `admin/vpn/zerotier`（VPN → ZeroTier），zh-cn 词条与 ACL 齐全；
  静态页 `zerotier/settings.js` HTTP 200。装完清过
  `/tmp/luci-indexcache*`，浏览器需硬刷新一次。
- 验证恢复脚本重复执行无报错；ZeroTier 重启后仍为同节点、
  同地址、ONLINE。
- R4A 的 ZT peer `162dcb1541` 曾短暂出现在 peers（RELAY、无收发）
  后消失；按用户要求暂不处理 R4A。
- OpenVPN/OpenGNB 仍在本机运行但无对端；N2N 仍 disabled；
  R3G 没有 WireGuard 配置/密钥。
