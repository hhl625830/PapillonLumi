#!/usr/bin/env bash
#
# T51 代码审查自动门禁 —— 只读巡检，绝不修改任何源码。
#
# 用法:  bash scripts/check_code_review_gates.sh
# 退出码: 0 = 无 FAIL（允许 WARN）；1 = 存在 FAIL，不得合入。
#
# 分工（重要：避免两处真源漂移）
#   * 分层断言 A/B/C/D（R1/R2/world 层/SoftAP 已删除）+ 全部宿主套件
#     = scripts/run_host_tests.sh 负责。本脚本直接调用它，不重复实现。
#     重复实现两套分层检查，最终必然一处更新一处不更新。
#   * 本脚本只补 run_host_tests.sh 不覆盖的三项：
#       C1  TODO 必须带门禁编号（AGENTS.md §2 派生规则 3）
#       C2  单文件规模（技术债，告警）
#       C3  L1 纯域模块的宿主测试覆盖（技术债，告警）
#
# 设计原则：FAIL 只留给"已确认是缺陷"的规则；规模与覆盖这类技术债只报 WARN。
# 否则一旦门禁长期红，最后一定是被 || true 掉，规则反而失效。

set -u
cd "$(cd "$(dirname "$0")/.." && pwd)" || exit 1

MAIN_DIR="main"
SCRIPTS_DIR="scripts"
# AGENTS.md §3：L1 DOMAIN 为纯类型与纯算法，无 SDK 依赖 => 必须可在 host 上单测
L1_MODULES="nest_page_state nest_response nest_device_store nest_papillon_protocol nest_rhythm_layout nest_rhythm_flight nest_rhythm_orbit"

TOTAL_FAIL=0
TOTAL_WARN=0

echo "=============================================================="
echo " 阶段 1/2  复用既有门禁 scripts/run_host_tests.sh"
echo "           （含 AGENTS.md §4 的 A/B/C/D 分层断言 + 全部宿主套件，"
echo "             本脚本不重复实现 R1/R2）"
echo "=============================================================="
if bash "$SCRIPTS_DIR/run_host_tests.sh" >/tmp/crg_host_tests.log 2>&1; then
    echo "  [ OK ] 分层断言 + 宿主套件全绿"
    tail -n 2 /tmp/crg_host_tests.log | sed 's/^/         /'
else
    echo "  [FAIL] 分层断言或宿主套件未通过 —— 这是合并的硬门槛，不是提示"
    grep -E "LAYER CHECK FAILED|^[a-z_]+ +FAIL" /tmp/crg_host_tests.log | head -20 | sed 's/^/         /'
    TOTAL_FAIL=$((TOTAL_FAIL + 1))
fi

echo
echo "=============================================================="
echo " C1  TODO 必须带门禁编号 (AGENTS.md §2 派生规则 3)"
echo "=============================================================="
g=0
bare=$(grep -rn 'TODO' "$MAIN_DIR" 2>/dev/null | grep -v 'TODO(' || true)
if [ -n "$bare" ]; then
    cnt=$(printf '%s\n' "$bare" | wc -l | tr -d ' ')
    echo "  [FAIL] 裸 TODO（未带门禁编号）$cnt 处："
    printf '%s\n' "$bare" | head -10 | sed 's/^/         /'
    g=$((g + 1))
else
    echo "  [ OK ] 全部 TODO 均带门禁编号"
fi
TOTAL_FAIL=$((TOTAL_FAIL + g))

echo
echo "=============================================================="
echo " C2  单文件规模（技术债，只告警）>1200 警戒 / >2000 需拆分计划"
echo "=============================================================="
g=0
for f in "$MAIN_DIR"/*.c; do
    n=$(wc -l <"$f" | tr -d ' ')
    b=$(basename "$f")
    if [ "$n" -gt 2000 ]; then
        echo "  [WARN] $b $n 行 —— 超过 2000，须给出拆分计划"
        g=$((g + 1))
    elif [ "$n" -gt 1200 ]; then
        echo "  [WARN] $b $n 行 —— 超过 1200 警戒线"
        g=$((g + 1))
    fi
done
[ "$g" -eq 0 ] && echo "  [ OK ] 无超大文件"
TOTAL_WARN=$((TOTAL_WARN + g))

echo
echo "=============================================================="
echo " C3  L1 纯域模块应有宿主单测（技术债，只告警）"
echo "=============================================================="
g=0
for m in $L1_MODULES; do
    if [ ! -f "$SCRIPTS_DIR/test_${m}.c" ]; then
        echo "  [WARN] $m 缺少 scripts/test_${m}.c"
        g=$((g + 1))
    fi
done
[ "$g" -eq 0 ] && echo "  [ OK ] L1 模块均有宿主测试"
TOTAL_WARN=$((TOTAL_WARN + g))

echo
echo "=============================================================="
echo " 汇总：FAIL = $TOTAL_FAIL   WARN = $TOTAL_WARN"
echo "=============================================================="
if [ "$TOTAL_FAIL" -gt 0 ]; then
    echo "结论：存在 FAIL，禁止合入。WARN 为技术债，需登记并排期。"
    exit 1
fi
echo "结论：无 FAIL，可进入人工审查环节。"
exit 0
