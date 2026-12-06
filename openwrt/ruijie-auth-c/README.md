# ruijie-auth-c — 协议核心与守护进程 C 实现

锐捷认证器的 C 重写：协议核心 + 传输 + 认证状态机 + 守护进程 + CLI。
行为与冻结的 Go 参考实现（`../ruijie-auth/`）一一对应，Go 源码保留为
oracle 与差分对象，不参与固件发布。

## 一致性契约

**任何改动都必须让 `make check` 保持 0 失败。** 协议语料由 Go 侧生成，
C 侧只负责复现，不接受"看起来对"。

已验证：

| 检查 | 平台 | 结果 |
|---|---|---|
| 主机 gcc | linux/amd64 | 964 / 964，0 失败；单元测试 187 / 187 |
| 交叉编译 | mips32 (musl, static) + qemu-mipsel | 964 / 964 + 187 / 187，0 失败 |
| **实机** | Xiaomi R4A Gigabit（OpenWrt 24.10.1, mips） | 964 / 964（P1 阶段）＋CLI 冒烟 |
| 外部锚点 | RFC 2759 NT-Response | `82309ecd…` 复现 |

除语料外，CLI 与守护进程在主机上与 Go 可执行文件做过字节级差分：

- `status`（文本 / JSON）、`log`、`accounts`、`servers`（含 lock/unlock/
  remove/rename 后的 `servers.json`）、`discovery`、`profile list|show|import`
  （导入后的 UCI 文件字节一致）、`selftest`、`--help`、未知命令、错误分支；
- `tail` 的长度行与 hex 行长度（nonce/fingerprint 随机，内容不比较）；
- 守护进程 `enabled=0` 与"无可用账号"两种循环：`status.json`、日志文本
  （去掉时间戳）、控制命令输出、SIGTERM 退出码全部一致；
- DirComm 心跳报文：seq 1–3 与 Go `BuildHeartbeat` 逐字节一致（单元测试
  内置向量）。

覆盖范围（协议语料）：

| 记录 | 说明 |
|---|---|
| `CRC16` | 私有头校验，含空输入与 100 字节随机 |
| `OBF` | 逐字节位反转取反，长度 0–255 |
| `PAD16` | 0–80 全部长度 |
| `MD4` / `MD5` | 含 55/56/63/64/119/120 边界（跨块填充） |
| `RC4` | `com.ruijie.www`、空 key（Go 返回 nil） |
| `ENC` | MD5 链式凭据加密，空密码与多块密码 |
| `MAC` | 大写/短横线/裸 12 位/非法/带空格 |
| `CHASH` | `DOMAIN\user` 与多字节用户名 |
| `NTRESP` | 含 RFC 2759 标准向量 |
| `MSRESP` | EAP-Response/MSCHAPv2 完整布局 |
| `TAIL` | 569 字节私有尾：空字段、多块密码、IPv6、StaticID、ServiceName、非默认版本/标志/头标志；另有 **300 组固定种子随机组合** |
| `EAPF` / `EAPC` | 802.1X 数据帧与 Start/Logoff 控制帧，含私有尾超出 EAPOL 长度、非法 MAC |
| `IDRESP` / `MD5RESP` | EAP-Response/Identity 与 MD5 |
| `PARSE` | EAPOL 解析：正常、错 EtherType、错类型、长度越界、截断 |
| `MSGS` | GB18030 私有段消息提取：声明长度开关、重复、纯 ASCII、空段，另有 60 组随机组合 |
| `TUNRESP` | PEAP/EAP-TLS 隧道响应帧（含 1400 字节载荷） |
| `TUNREQ` / `TUNPARSE` | 隧道请求判定与 L/T 标志、长度前缀解析、截断拒绝 |

`vectors.txt` 已入库（697 KB），C 侧无需 Go 即可自检。

## 守护层

| 模块 | 对应 Go | 内容 |
|---|---|---|
| `src/config.c` | `internal/config` | UCI `config auth` / `config account`，默认值、账号池顺序与上限、无引号/`'\''` 处理 |
| `src/profile.c` | `internal/profile` | 档案 JSON、`config auth` 重写、时间戳备份、字段顺序 |
| `src/status.c` | `internal/status` | `/var/run/ruijie-auth/status.json`，字段顺序/omitempty/原子写 |
| `src/control.c` | `internal/control` | Unix socket JSON 协议、8 槽命令队列、`守护进程忙` |
| `src/servers.c` | `internal/servers` | `servers.json` / `discovery.json`，权限与原子写 |
| `src/logging.c` | `internal/logging` | `2006/01/02 15:04:05 [信息] …`，stdout + 1 MiB 轮转文件 |
| `src/net.c` | `internal/netcfg` + `internal/network` | ubus 设备解析、WAN 候选排序、MAC 读写、IPv4/网关采集 |
| `src/transport.c` | `internal/transport` | AF_PACKET `ETH_P_PAE`、混杂/PAE 组播回退、`PACKET_OUTGOING` 过滤 |
| `src/supplicant.c` | `internal/supplicant` | EAP-MD5 帧级状态机、PEAP/EAP-TLS 常驻循环、重试/静默期/心跳/控制命令 |
| `src/peap_tls.c` | `internal/protocol/peap.go` | PEAP 分片、TLS 隧道（mbedTLS）、Phase 2 MSCHAPv2 |
| `src/dircomm.c` | `internal/dircomm` | SAM 直通心跳：TLV + 53×128 反重放表 + DES-CBC，3 次未答重认证 |
| `src/connectivity.c` | `internal/connectivity` | 真实 DNS 查询 / TCP 53 / HTTPS 回退，`SO_BINDTODEVICE` |
| `src/daemon.c` | `internal/daemon` | 主循环、静默时段、暂停/注销/重试、服务器学习、`status.json` 上下文 |
| `src/main.c` + `src/cli_args.c` | `cmd/ruijie-auth` | 全部 18 个子命令与 Go `flag` 语义 |

PEAP 与 EAP-TLS 的 TLS 由 mbedTLS 3.6.7 提供（TLS 1.0–1.2，与 Go 版本
上限一致），静态链接进二进制。TLS 错误文本来自 mbedTLS，与 Go 的
`crypto/tls` 措辞不同；这是唯一有意保留的差异，仅影响错误字符串。

## 用法

```sh
# 协议层 + 单元测试（不需要 mbedTLS）
make check

# 主机守护进程（需要 mbedTLS 静态库；脚本会下载并校验 3.6.7）
sh scripts/build-mbedtls-static.sh
make daemon MBEDTLS_DIR=$PWD/build/deps/mbedtls

# 交叉编译到路由器（静态 mipsel）
CC=mipsel-openwrt-linux-musl-gcc \
PREFIX=$HOME/mbedtls-mipsel sh scripts/build-mbedtls-static.sh
make mipsel MIPS_CC=mipsel-openwrt-linux-musl-gcc \
    MBEDTLS_DIR=$HOME/mbedtls-mipsel

# qemu 验证交叉产物
qemu-mipsel ./build/vectorcheck vectors.txt
qemu-mipsel ./build/cunit

# 重新生成语料并跑完整差分（需要 Go 1.25）
sh ../scripts/check-c-port.sh
```

ipk（与 Go 包同名 `ruijie-auth`，可直接替换）：

```sh
VERSION=0.15.0-c1 MIPS_CC=mipsel-openwrt-linux-musl-gcc \
MBEDTLS_DIR=$HOME/mbedtls-mipsel \
sh scripts/build-ipk-ruijie-auth-c.sh     # -> openwrt/build/ipk-c/*.ipk
```

MIPS32 静态守护进程约 968 KB（strip 后）；协议层 `vectorcheck` 约 100 KB。

## 目录

```
include/proto.h        协议层公共接口（调用方拥有全部缓冲区）
include/*.h            守护层模块接口
include/gbk_table.h    由 cmd/gbktable 生成，23,940 条 GBK→Unicode
include/dircomm_table.h 由 internal/dircomm/table.bin 生成，53×128
src/crc16.c … src/peap.c  协议层（见上表）
src/util.c             Go 语义工具：字符串/JSON 转义/时间/随机/errno 文本
src/json.c             RFC 8259 解析器 + Go `MarshalIndent` 兼容输出
src/privateprops.c     EAP-Success/Failure 私有属性解析（RC4/GBK/段 1–5）
src/gbk_encode.c       UTF-8→GBK（由 GBK 表构建反查索引）
src/vectorcheck.c      协议差分器（读取 Go 语料）
tests/                 主机单元测试（配置/档案/CLI/JSON/状态/属性/心跳）
scripts/build-mbedtls-static.sh   mbedTLS 3.6.7 静态构建
```

GBK 表由 `openwrt/ruijie-auth/cmd/gbktable` 生成并入库。编码器只产出两字节
GBK：四字节 GB18030 输入（生僻字、emoji）会返回错误，与解码器的拒绝行为
一致；厂商客户端实际下发和校园网凭据实际使用的都是两字节 GBK/ASCII。

## 已知边界

- 用户名/密码按字节长度传入，不经 C 字符串，避免 NUL 截断。
- `build_tail` 要求调用方显式提供 nonce 与 fingerprint；守护层按 Go 的
  `RandomHex(16/64)`（32/128 字节大写 hex）生成。
- PEAP 证书校验开关与 Go 一致：`VerifyServerCertificate` 固定 false，
  仅做 TLS 1.0–1.2 握手；EAP-TLS 同样不校验证书。
- 随机语料使用固定种子 `20261205`；语料文件已入库，重生成不要求跨
  Go 版本可复现。
- 主机 `make daemon` 需要 mbedTLS 头文件与静态库；`make check` 不需要。
