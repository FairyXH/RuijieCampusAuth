# ruijie-auth-c — 协议核心 C 实现

锐捷认证器的 C 重写。当前阶段完成 **P1：纯函数协议层**，与冻结的 Go
参考实现逐字节一致。Go 源码保留在 `../ruijie-auth/`，同时作为生成黄金
语料的 oracle，不参与固件发布。

## 一致性契约

**任何改动都必须让 `make check` 保持 0 失败。** 语料由 Go 侧生成，
C 侧只负责复现，不接受"看起来对"。

已验证：

| 检查 | 平台 | 结果 |
|---|---|---|
| 主机 gcc | linux/amd64 | 964 / 964，0 失败 |
| 交叉编译 | mips32 (musl, static) + qemu-mipsel | 964 / 964，0 失败 |
| **实机** | Xiaomi R4A Gigabit（OpenWrt 24.10.1, mips） | **964 / 964，0 失败** |
| 外部锚点 | RFC 2759 NT-Response | `82309ecd…` 复现 |

实机验证方式：静态编译 `vectorcheck`（strip 后 184,160 字节），经 SSH 传到
`/tmp` 执行，只读取本地语料，**不打开任何网络接口、不建立任何套接字**，
跑完立即删除二进制与语料；分发前后的 SHA-256 两端一致。

覆盖范围：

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

## 用法

```sh
# 只跑 C（语料已在仓库里）
make && ./build/vectorcheck vectors.txt

# 重新生成语料并跑完整差分（需要 Go 1.25）
sh ../scripts/check-c-port.sh

# 交叉编译到路由器
make CC=mipsel-openwrt-linux-musl-gcc LDFLAGS=-static
```

MIPS32 静态产物约 100 KB（strip 后）；完整二进制 374 KB（含调试信息）。
这是 P1 的子集，P2/P3 会加入传输与守护部分，但仍应显著低于 1 MB。

## 目录

```
include/proto.h        公共接口（调用方拥有全部缓冲区）
include/gbk_table.h    由 cmd/gbktable 生成，23,940 条 GBK→Unicode
src/crc16.c            私有头校验
src/obfuscate.c        位反转取反 + Pad16
src/md5.c              RFC 1321（凭据链与私有属性用）
src/md4.c              RFC 1320（MSCHAPv2 用）
src/rc4.c              com.ruijie.www 密钥流
src/des.c              FIPS 46-3 单块加密（MSCHAPv2）
src/privatetail.c      MAC 规范化、凭据加密、569 字节私有尾
src/mschapv2.c         UTF-16LE、SHA-1、ChallengeHash、NT-Response、响应帧
src/gbk.c              GBK 解码（表驱动，二进制查找）
src/eapol.c            802.1X 帧、Identity/MD5 响应、EAP 解析、消息提取
src/peap.c             PEAP / EAP-TLS 隧道帧
src/vectorcheck.c      差分器（读取 Go 语料）
```

GBK 表由 `openwrt/ruijie-auth/cmd/gbktable` 生成并入库，解码器只支持两字节
GBK；四字节 GB18030 序列会导致解码失败，消息提取随即跳过该候选（与 Go
遇到不可映射输入时的可观察结果一致）。厂商客户端实际下发的是两字节 GBK。

PEAP 的三个 unexported 帧函数通过 `internal/protocol/vector_hooks.go` 暴露给
语料生成器，该文件只做转发，不改变行为。

## 尚未移植

| 阶段 | 内容 | 状态 |
|---|---|---|
| P2a | EAPOL 帧、Identity/MD5 响应、EAP 解析、消息提取、PEAP/EAP-TLS 隧道帧 | 已完成（964 项差分） |
| P2b | AF_PACKET 收发、PEAP 分片与隧道状态机、TLS 引擎（mbedTLS） | 未开始 |
| P3 | 守护循环、账号池、服务器学习、CLI 18 子命令、status.json | 未开始 |
| P4 | ipk 打包、跨架构、固件集成、A/B 切换 | 未开始 |

私有属性解析（5 段 + GBK 消息）依赖 GBK↔Unicode 码表：musl 的 iconv
不支持 GBK（已实测），移植时随源码内置约 96 KB 码表，不依赖 libiconv。

## 已知边界

- `build_tail` 要求调用方显式提供 nonce 与 fingerprint；Go 的随机默认
  值属于守护层职责，P3 实现。
- 用户名/密码按字节长度传入，不经 C 字符串，避免 NUL 截断。
- 随机语料使用固定种子 `20261205`；语料文件已入库，重生成不要求跨
  Go 版本可复现。
