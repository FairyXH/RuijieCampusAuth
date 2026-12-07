# 弃用：锐捷认证 / 网络保活的 Go 版（2026-12-06）

## 结论

`ruijie-auth` 与 `netalive` 的 Go 实现已于 2026-12-06 归档到
`openwrt/archive/`，**不再构建、不再内置进任何固件**。正式实现是
1:1 移植的 C 版：

| 插件 | 正式版本 | 源码 | 产物 |
|---|---|---|---|
| 锐捷认证 | 0.15.0-c3 | `openwrt/ruijie-auth-c/` | `ruijie-auth_0.15.0-c3_mipsel_24kc.ipk`（536KB，静态） |
| 网络保活 | 0.5.0-c3 | `openwrt/netalive-c/` | `netalive_0.5.0-c3_mipsel_24kc.ipk`（61KB，依赖 libcurl4） |

## 为什么弃用

- **体积**：Go 认证器 8.1MB、保活 7.4MB；C 版分别 969KB、112KB。
  R4A 只有 16MB 闪存，C 版才让精简固件同时装下认证和保活。
- **依赖**：C 版不依赖 Go 运行时；认证器静态链接 mbedTLS，保活只用
  libcurl4（镜像本来就有 curl）。
- **行为**：C 版按 Go 源码 1:1 移植；协议核心 964/964、单测 193/0，
  CLI/status/log 输出逐字节一致；保活在 R4A 实测 52.85/10.56 Mbps，
  在 R3G 实测 50.05/8.29 Mbps。
- **构建**：镜像构建直接使用 C 版 ipk，不再需要 Go 交叉编译。

## 兼容性

- UCI 配置完全不变：`/etc/config/ruijie-auth`、`/etc/config/netalive`
  及各自的 source 段原样可用。
- 数据目录不变：`/etc/ruijie-auth/`、`/etc/netalive/stats.json`；
  首启 defaults 已把两者加入 `keep.d`，sysupgrade 保留。
- 命令路径不变：`/usr/sbin/ruijie-auth`、`/usr/sbin/netalive`。
- LuCI 页面不变：`luci-app-ruijie-auth`、`luci-app-netalive`。

## 归档位置

- 源码：`openwrt/archive/go-ruijie-auth/`、`openwrt/archive/go-netalive/`
- 构建脚本：`openwrt/archive/scripts/`（路径按原目录书写，复用需调整）
- 说明：`openwrt/archive/README.md`

历史 Go 版 ipk 仍保留在 `openwrt/ipk/` 与机型工具包的 `Backup/` ，
仅用于回滚参考；不再提供支持。
