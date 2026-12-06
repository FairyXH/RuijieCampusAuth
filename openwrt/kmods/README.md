# 定制的内核模块叠加层

这里存放**随镜像内置**的替换模块。构建时 `build-image.sh`（完整版）与
`build-target.sh`（精简版）会把 `kmods/<内核版本>/` 下的文件复制进
Image Builder 的 `FILES` 覆盖层；包安装完成后覆盖同路径的官方模块，
因此 opkg 里 `kmod-*` 的版本号不变，只有磁盘上的 `.ko` 被替换。

不想要任何替换时，构建加 `UNLOCK_CFG80211=0`。

## 6.6.144/cfg80211.ko

| 项 | 值 |
|---|---|
| 用途 | 无线频段解锁：任意国家码全信道、DFS 不等 CAC、功率不压 EIRP |
| 来源 | `MiR3G_V1-Openwrt/source-patches/wireless-unlock/` 的 350–353 四个补丁 |
| 基线 | backports 6.12.96（`kmod-cfg80211` 包版本 `6.6.144.6.12.96-r1`） |
| 大小 | 391,956 B |
| md5 | `05a8b5e953d3444c1b0d6d2a3b2305b8` |
| vermagic | `6.6.144 SMP mod_unload MIPS32_R2 32BIT` |
| depends | `compat` |
| MODVERSIONS | 未启用（无 `__versions` 段） |

补丁只改 cfg80211：去掉 DFS / NO-IR 标志、`cfg80211_chandef_dfs_required()`
恒 0、无监管规则时返回兜底频率表、`max_power` 恢复驱动 `orig_mpwr`。
内核、mac80211、mt76 均未改动；实测符号数（321 个 FUNC）与官方模块一致。

同一个模块也作为独立 ipk 提供（`MiR3G_V1_Openwrt_kmod-cfg80211.ipk` /
`MiR4A_V1_Openwrt_kmod-cfg80211_6.6.144.ipk`），用于已装机器的免刷热替换：
`opkg install --force-reinstall <ipk>` 后重启。

> 这是非标准监管行为，只应在受控环境使用。EEPROM/固件仍对实际发射功率
> 做硬件限幅。
