# netalive C 重构规格（openwrt/netalive-c）

目标：把 `openwrt/netalive`（Go）行为等价地重写为 C，替换两个镜像里的
netalive，并让 R4A 精简版也能装（Go 版 2.5MB，R4A 放不下）。

## 事实源

- `docs/NETALIVE.md`：工作原理、UCI、状态机、限速语义
- `openwrt/netalive/internal/**`：Go 实现（config/accounting/streamer/
  engine/probe/nodes/netdev/statusfile）
- `openwrt/netalive/files/**`：UCI 模板、init、ua3f-bypass（保持不变）
- `openwrt/luci-app-netalive/**`：LuCI 页面（保持不变，读同一 status 文件）

## 必须保持的行为

1. **UCI**：`/etc/config/netalive`，同一组 option：
   `enabled idle keep_down keep_up enable_down enable_up window_enabled
   window_start window_end backoff_base backoff_max probe_min egress`；
   `downsource`/`upsource` 段：`name url method enabled`。
   解析语义与 `internal/config/config.go` 一致（含引号、list egress、
   默认值、窗口 clamp、ComplementWindow）。
2. **nft 计数**：表 `inet netalive`，set `egress`（type ifname），四个
   counter `self_tx/other_tx/self_rx/other_rx`，mark `0x4e41`：
   - mkct(output)：`meta mark 0x4e41 ct mark set 0x4e41`
   - acct_tx(postrouting, oifname @egress)：mark 命中→self_tx，否则 other_tx
   - acct_rx(prerouting, iifname @egress)：ct mark 命中→self_rx，否则 other_rx
   启停时建/删表；每周期用 ubus 解析 egress 设备并同步 set。
3. **流**：
   - 上行：chunked POST（或 `method` 覆盖），随机 1MiB 块每 60s 重生成，
     内容 `application/octet-stream`，UA `netalive-keepalive/1.0`，
     按 keep_up 令牌桶限速；对端返回即结束。
   - 下行：GET，读入丢弃，按 keep_down 限速。
   - 所有 socket `SO_MARK=0x4e41`（失败视为致命：未打标会污染空闲判定）。
   - 无进度 60s 判定 stall → 轮换；拨号 10s 超时。
4. **状态机**（与 engine.go 一致）：
   - watch：6s 滑动窗口，3 次 2s 采样都低于 idle → probe
   - 任一 2s 即时值 ≥ idle → 立即让行（≤2s），5s 冷却
   - probe：逐源探测 3s，速率 ≥ probe_min 则 active；全失败按
     backoff_base..backoff_max 指数退避，60s 后重试
   - active：源失败轮换；窗口外/禁用则停
   - 配置 mtime 变化 2s 内热加载
   - SIGTERM 清理 nft 表
5. **状态文件**：与 `statusfile.go` 相同 JSON 字段与路径，LuCI 直接读。
6. **节点池**：`nodes.go` 的 speedtest.cn 列表导入/公共 DNS 解析要保留
   （可用 libcurl + 自写 DNS？若公共 DNS 解析成本高，可先用系统解析并
   在文档标注差异；不允许静默删功能）。
7. **窗口**：与 `window.go` 相同。

## 实现建议

- 目录：`openwrt/netalive-c/{include,src,tests,Makefile}`
- HTTP(S)：libcurl（easy API）：
  - `CURLOPT_SOCKOPTFUNCTION` 里 `setsockopt(SO_MARK)`；
  - 下行 `CURLOPT_WRITEFUNCTION` 丢弃并按 pacer 等待；
  - 上行 `CURLOPT_UPLOAD`/`CURLOPT_READFUNCTION` + `CURLOPT_INFILESIZE_LARGE`
    未知长度 → 强制 `Transfer-Encoding: chunked`，read 回调内做 pacer；
  - `CURLOPT_SSL_VERIFYPEER/HOST` 默认开启，CA 用 `/etc/ssl/certs`；
  - `CURLOPT_NOSIGNAL=1`。
- 进程/线程：单进程多线程（pthread）或 poll 单线程；保持简单、可读。
- 依赖：`libc, libcurl, nftables`（nft 二进制），不要依赖 Go。
- 构建：在 VM 的 SDK 里先编 curl 以取得头文件/库：
  `cd ~/src/sdk-24.10.8 && ./scripts/feeds update -a && ./scripts/feeds install curl`
  然后 `make package/libs/curl/compile`（包路径以 feeds 为准）。
  用 `staging_dir/toolchain-mipsel_24kc_gcc-13.3.0_musl/bin/mipsel-openwrt-linux-musl-gcc`
  加 `-I staging_dir/target-mipsel_24kc_musl/usr/include -L .../usr/lib`
  静态链接 libcurl 或动态（动态需镜像带 libcurl，已有 curl 包）。
- 打包：`scripts/build-ipk-netalive-c.sh` 产出
  `netalive-c_<ver>_mipsel_24kc.ipk`，复用现有 files/ 与 LuCI。
- 版本：`0.5.0-c1`，安装后 `netalive` 命令路径不变（/usr/sbin/netalive）。

## 验证

- 主机侧单元测试：config 解析（对照 config_test.go 用例）、pacer 速率、
  window 补集。
- 目标侧：交叉编译产物 `file` 为 MIPS 32-bit；在 R4A 上临时安装 ipk
  （enabled=0），手动 `netalive -dry-run`（若实现）或短时启动，确认：
  nft 表建立/计数器增长、状态文件 JSON、SIGTERM 清理；不得长期启用、
  不得改生产配置；测试后卸载或保持 disabled。
- 交付：Go 版仍保留在仓库（存档），镜像构建切到 C 版后 R3G/R4A 均减小。

## 2026-12-07 验证修正（0.5.0-c3）

- **本地时间**：Go 版二进制内嵌 tzdata，`TZ=Asia/Shanghai` 可解析；
  C 版直接 `localtime_r`，在无 `/usr/share/zoneinfo` 的镜像上回退
  UTC，导致窗口与日/周/月统计偏 8 小时。已在 `util.c` 增加
  `wall_localtime()`：TZ 为无法解析的时区名时，解析 `/etc/TZ` 的
  POSIX 偏移（与 `ruijie-auth` 的 `local_time()` 同一套逻辑），
  `wall_now_tm`、`stats.c` 全部改走该函数。
- **输入校验**：`probe --direction` 现与 `nodes` 一致，只接受
  `down|up`，其它值报错 exit 2（此前静默按双向探测）。
- 目标侧实测（R3G，本地 12:19）：status 时间 12:19、
  `window.in_window=true`、`saved_at` 12:19；active 时
  50/8 Mbps 限速与 nft self 计数同步增长；让行 ≤2s。
