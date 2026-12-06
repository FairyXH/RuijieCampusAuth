# 固件插件准入规则（红线）

适用于 R4A、R3G 及后续所有定制固件、精简版与完整版。构建脚本、镜像
清单、工具包 README 都必须遵守本文件。

## 1. 判定标准

一个插件是否允许**内置进固件**，只看它是否**强依赖某一家厂商的中心
服务**（需要登录该厂商账号、或没有该厂商服务器就无法工作）：

| 类型 | 例子 | 内置 |
|---|---|---|
| 强依赖单一厂商中心服务（即使客户端开源） | ZeroTier、SAKURA frp（natfrp）、雷神加速器 | **禁止** |
| 开源、可连接任意服务器或可自建服务端 | `frpc`、OpenGNB、N2N、WireGuard、https-dns-proxy | 允许 |
| 无外部依赖的本地功能 | nlbwmon、SQM、mwan3、watchcat、UA2F、ruijie-auth、netalive | 允许 |

判断口径：**能不能换服务器/自建服务端**。能，就可以内置；只能连厂商
那一家的，就不能内置，也不能默认启用、预装或预置其配置。

## 2. 禁止内置清单（红线）

- ZeroTier（`zerotier`、`luci-app-zerotier`）
- SAKURA frp（`natfrp-service`、`natfrp-frpc`、`/etc/natfrp`、LuCI 页）
- 雷神加速器及其他需要厂商账号/客户端的加速器

这些插件可以按用户要求**手动 ipk 安装**，但不得出现在镜像包列表、
`EXTRA_PACKAGES`、`DEFAULT_PACKAGES`、`FILES` 覆盖层或首启默认配置中。

## 3. 允许内置清单（当前）

R4A 精简版（0.13.x 基线）：

- 认证：`ruijie-auth`（Go 版内置；C 版 ipk 可选）
- 校园/链路：UA2F、mwan3、SQM+CAKE、watchcat、nlbwmon、vnstat2、
  miniupnpd、p910nd、WoL、https-dns-proxy
- 网络基础：`kmod-tun`（供可选 VPN ipk 使用）、`frpc`（可指向任意
  frps；R3G 完整版内置，R4A 精简版按空间取舍）
- 无线：解锁 `cfg80211`、Vantage 主题

R3G 完整版（0.14.0 基线，下一版按本规则重编）：

- 上述全部 + OpenClash/mihomo、USB 全家桶、usbip、frpc
- **移除**：`zerotier`、`natfrp`（0.14.0 现场版曾内置，属历史产物，
  下一版不再包含）

计划加入（VPN 分类，配 LuCI + 简体中文）：

- **OpenGNB**：去中心化、可自建 index/forward 节点、C 实现、
  mipsel_24kc 交叉编译产物约 330KB。**允许内置**（可自建/可换 index），
  也可作为 ipk 安装；当前交付先提供 ipk。
- **N2N**：轻量 P2P，可自建 supernode；**允许内置**（官方 feed 无包，
  需自行交叉编译），空间允许时提供。

## 4. 非内置插件的交付与保留

- 以 ipk 交付，附 LuCI 页面与 `zh-cn` 词条；菜单归入 VPN（或对应分类）。
- 配置写入 `/etc/config/*`（conffile），sysupgrade 自动保留。
- 包本体不会随 sysupgrade 保留（overlay 会重建）。需要“升级后仍在”时：
  1. 把 ipk 与 `install.sh` 放进 `/etc/custom-packages/`（该目录由
     `/lib/upgrade/keep.d/custom-packages` 保留），首启自动安装；或
  2. 由工具包在刷机后重新 `opkg install`。
- 不在镜像里预置上述插件的配置或启用状态。

## 5. 构建检查

- `build-image.sh` / `build-target.sh` 的包列表不得出现第 2 节的名字。
- 每次构建后核对 manifest：`grep -iE 'zerotier|natfrp' manifest` 必须为空。
- 工具包 README 的“内置功能”与“可选 ipk”两栏必须与实际镜像一致。
