#!/bin/sh
S=/var/run/netalive/status.json
F=/etc/netalive/stats.json
fail=0
ok()  { echo "PASS  $1"; }
bad() { echo "FAIL  $1"; fail=$((fail+1)); }
# 从单行 JSON 片段取值：按逗号切分后按 key 精确取，避免贪婪匹配
num() { echo "$1" | tr ',' '\n' | sed -n "s/.*\"$2\":\([0-9][0-9]*\).*/\1/p" | head -1; }
str() { echo "$1" | tr ',' '\n' | sed -n "s/.*\"$2\":\"\([^\"]*\)\".*/\1/p" | head -1; }
boo() { echo "$1" | tr ',' '\n' | sed -n "s/.*\"$2\":\(true\|false\).*/\1/p" | head -1; }
obj() { grep -o "\"$1\":{[^}]*}" $S 2>/dev/null | head -1; }

echo "=== 版本/进程 ==="
echo "      $(/usr/sbin/netalive version)"
PID=$(pidof netalive)
if [ -n "$PID" ]; then
  UP=$(awk '{print int($1)}' /proc/uptime); PS=$(awk '{print int($22/100)}' /proc/$PID/stat)
  ok "daemon 运行 pid=$PID，已运行 $(( (UP-PS)/60 )) 分钟"
else
  bad "daemon 未运行"
fi

echo "=== 状态 ==="
ST=$(str "$(cat $S)" state)
MSG=$(str "$(cat $S)" message)
echo "      state=$ST"; echo "      message=$MSG"
case "$ST" in
  active|watch|probing|cooldown|backoff|paused|noegress|disabled) ok "状态值合法";;
  *) bad "未知状态 '$ST'";;
esac

W=$(obj window)
WEN=$(boo "$W" enabled); WS=$(num "$W" start); WE=$(num "$W" end); IN=$(boo "$W" in_window)
echo "      window enabled=$WEN ${WS}-${WE} in_window=$IN"
if [ "$WEN" = "true" ] && [ -n "$WS" ] && [ -n "$WE" ]; then
  H=$(date +%H); MIN=$(date +%M); H=${H#0}; MIN=${MIN#0}
  [ -z "$H" ] && H=0; [ -z "$MIN" ] && MIN=0
  M=$(( H * 60 + MIN ))
  if [ "$WS" -lt "$WE" ]; then
    if [ "$M" -ge "$WS" ] && [ "$M" -lt "$WE" ]; then EXP=true; else EXP=false; fi
  else
    if [ "$M" -ge "$WS" ] || [ "$M" -lt "$WE" ]; then EXP=true; else EXP=false; fi
  fi
  [ "$EXP" = "$IN" ] && ok "窗口判定一致 (系统时间 ${M}min expect=$EXP)" || bad "窗口判定不符 expect=$EXP report=$IN"
  [ "$IN" = "true" ] && [ "$ST" = "paused" ] && bad "窗口内却 paused"
  [ "$IN" = "false" ] && [ "$ST" = "active" ] && bad "窗口外却 active"
  if [ "$IN" = "false" ] && [ "$ST" != "paused" ]; then bad "窗口外未暂停 (state=$ST)"; fi
fi

echo "=== 计数/速率 ==="
ctr() { nft -j list counter inet netalive $1 2>/dev/null | grep -o '"bytes": [0-9]*' | grep -o '[0-9]*'; }
srx=$(ctr self_rx); stx=$(ctr self_tx); orx=$(ctr other_rx); otx=$(ctr other_tx)
if [ -n "$srx" ] && [ -n "$stx" ] && [ -n "$orx" ] && [ -n "$otx" ]; then
  ok "nft 四路计数可读 self ${stx}/${srx} other ${otx}/${orx}"
else
  bad "nft 计数不可读（表丢失？）"
fi
R=$(obj rates)
RS=$(num "$R" self_tx); RR=$(num "$R" self_rx)
KD=$(num "$(cat $S)" keep_down_bps); KU=$(num "$(cat $S)" keep_up_bps)
echo "      上报 self_tx=${RS:-0} self_rx=${RR:-0} bps，上限 ↓${KD} ↑${KU}"
awk -v up="${RS:-0}" -v down="${RR:-0}" -v kd="${KD:-1}" -v ku="${KU:-1}" 'BEGIN{
  # self_rx = 下行（收到），self_tx = 上行（发出）
  printf "%s  下行 %.2f / %.2f Mbps\n", (down > kd*1.2+3e6 ? "FAIL  超限" : "PASS  在限内"), down/1e6, kd/1e6
  printf "%s  上行 %.2f / %.2f Mbps\n", (up > ku*1.2+3e6 ? "FAIL  超限" : "PASS  在限内"), up/1e6, ku/1e6
}'

echo "=== 统计 ==="
if [ -f "$F" ]; then
  D=$(grep -o '"day":{[^}]*}' $F|head -1); Wk=$(grep -o '"week":{[^}]*}' $F|head -1)
  Mo=$(grep -o '"month":{[^}]*}' $F|head -1); To=$(grep -o '"total":{[^}]*}' $F|head -1)
  for pair in "day:$D" "week:$Wk" "month:$Mo" "total:$To"; do
    n=${pair%%:*}; o=${pair#*:}
    echo "      $n key=$(str "$o" key) tx=$(num "$o" tx) rx=$(num "$o" rx)"
  done
  echo "      saved_at=$(str "$(cat $F)" saved_at)"
  DT=$(num "$D" tx); WT=$(num "$Wk" tx); MT=$(num "$Mo" tx); TT=$(num "$To" tx)
  if [ "${DT:-0}" -le "${WT:-0}" ] && [ "${WT:-0}" -le "${MT:-0}" ] && [ "${MT:-0}" -le "${TT:-0}" ]; then
    ok "统计桶单调不减"
  else
    bad "统计桶违反 day=$DT week=$WT month=$MT total=$TT"
  fi
  # 落盘最多滞后 30 分钟：只要求文件不领先运行期，且滞后不超过 45 分钟
  TOT=$(obj totals); TXB=$(num "$TOT" tx_bytes)
  if [ -n "$TXB" ] && [ -n "$TT" ]; then
    awk -v run="$TXB" -v file="$TT" 'BEGIN{
      if (file+0 > run+0) printf "FAIL  stats 领先运行期 file=%.0f run=%.0f\n", file, run
      else printf "PASS  统计未领先运行期 (file=%.0f run=%.0f)\n", file, run
    }'
    SA=$(str "$(cat $F)" saved_at)
    if [ -n "$SA" ]; then
      TS=$(date -d "$SA" +%s 2>/dev/null)
      NOWS=$(date +%s)
      if [ -n "$TS" ]; then
        SAGEMIN=$(( (NOWS - TS) / 60 ))
        if [ "$SAGEMIN" -gt 45 ]; then
          bad "统计落盘滞后 ${SAGEMIN} 分钟（应 ≤30，含余量 45）"
        else
          ok "统计落盘新鲜（${SAGEMIN} 分钟前）"
        fi
      fi
    fi
  fi
else
  bad "stats 文件缺失"
fi

echo "=== 日志 ==="
logread 2>/dev/null | grep netalive | tail -5

echo "=== 资源 ==="
free | awk '/Mem:/{printf "      内存 used=%dMB avail=%dMB  ", $3/1024, $7/1024}'
echo "load1=$(awk '{print $1}' /proc/loadavg)"

echo
echo "RESULT: $fail 项失败"
