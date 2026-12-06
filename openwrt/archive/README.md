# 归档：原 Go 版插件

这里保存 C 重写之前的 Go 实现，只作历史参考，**不再构建、不再随固件
发布**。正式实现是：

- `openwrt/ruijie-auth-c/` —— 锐捷认证 C 版（0.15.0-c1）
- `openwrt/netalive-c/` —— 网络保活 C 版（0.5.0-c1）

内容：

| 路径 | 说明 |
|---|---|
| `go-ruijie-auth/` | 原 Go 认证器（0.13.x / 0.14.x），含 cmd/internal、init、defaults |
| `go-netalive/` | 原 Go 保活守护进程（0.4.x / 0.5.0） |
| `scripts/build-ipk.sh` | 构建 Go 认证器 ipk |
| `scripts/build-ipk-netalive.sh` | 构建 Go 保活 ipk |
| `scripts/build-go.sh` | 直接交叉编译 Go 二进制 |
| `scripts/build-go-netalive.sh` | 同上，保活 |
| `scripts/build-arches.sh` | 多架构 Go 构建入口 |

注意：归档脚本里的 `$ROOT/ruijie-auth`、`$ROOT/netalive` 仍按原目录
书写。若要重新构建，需要把对应目录移回 `openwrt/`，或自行改路径。

历史 ipk（Go 版）仍在 `openwrt/ipk/` 与各机型工具包的 `Backup/` 下，
仅用于回滚参考。弃用说明见 `docs/DEPRECATED_GO_PLUGINS.md`。
