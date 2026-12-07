#!/usr/bin/env bash
# Python 子集（Py-A）翻译器回归：对每个 test/py/*.py 运行 ./main，
# 与 CPython 生成的 .expected 逐字节比对（忽略模块装载日志）。
# 另含 imports（多模块）与 errors（不支持构造）两组。
set -u
cd "$(dirname "$0")"

MAIN=${MAIN:-./main}
FILTER='^(test_runtime_load_from_string|Module dumped|Module compressed|Module loaded|\[Py\] 自动翻译依赖:)'
pass=0; fail=0

echo "== 内联前奏自检（--py-dump-prelude 并能被解释器编译） =="
if timeout 30 "$MAIN" --py-dump-prelude > /tmp/am_py_prelude_dump.scm 2>/dev/null \
   && timeout 30 "$MAIN" /tmp/am_py_prelude_dump.scm >/dev/null 2>&1; then
    echo "PASS prelude"; pass=$((pass+1))
else
    echo "FAIL prelude"; fail=$((fail+1))
fi
rm -f /tmp/am_py_prelude_dump.scm

echo "== 单文件用例 =="
for f in test/py/*.py; do
    exp="${f%.py}.expected"
    [ -f "$exp" ] || { echo "SKIP $f（缺少 expected）"; continue; }
    got=$(timeout 30 "$MAIN" "$f" 2>&1 | grep -v -E "$FILTER")
    if [ "$got" = "$(cat "$exp")" ]; then
        echo "PASS $f"; pass=$((pass+1))
    else
        echo "FAIL $f"; fail=$((fail+1))
        diff <(cat "$exp") <(printf '%s\n' "$got") | head -12
    fi
done

nports=$(ls test/py/scheme_ports/*.py 2>/dev/null | wc -l)
echo "== Scheme 用例移植（test/py/scheme_ports，$nports 个） =="
# 先把移植模块翻译成同名 .scm（供 import 解析；animac.py 是 CPython shim，跳过）。
# 每个 .py 顶部都带 __main__ 守卫，因此 import 时不会执行自测。
for f in test/py/scheme_ports/*.py; do
    base=$(basename "$f" .py)
    [ "$base" = "animac" ] && continue
    timeout 30 "$MAIN" --py-translate "$f" >/dev/null 2>&1
done
for f in test/py/scheme_ports/*.py; do
    base=$(basename "$f" .py)
    [ "$base" = "animac" ] && continue
    exp="${f%.py}.expected"
    [ -f "$exp" ] || { echo "SKIP $f（缺少 expected）"; continue; }
    got=$(timeout 30 "$MAIN" "$f" 2>&1 | grep -v -E "$FILTER")
    if [ "$got" = "$(cat "$exp")" ]; then
        echo "PASS $f"; pass=$((pass+1))
    else
        echo "FAIL $f"; fail=$((fail+1))
        diff <(cat "$exp") <(printf '%s\n' "$got") | head -12
    fi
done
rm -f test/py/scheme_ports/*.scm

echo "== 多模块导入 =="
$MAIN --py-translate test/py/imports/mod.py 2>/dev/null
exp=test/py/imports/expected.txt
got=$($MAIN test/py/imports/main.py 2>&1 | grep -v -E "$FILTER")
if [ "$got" = "$(cat "$exp")" ]; then
    echo "PASS test/py/imports/main.py"; pass=$((pass+1))
else
    echo "FAIL test/py/imports/main.py"; fail=$((fail+1))
    diff <(cat "$exp") <(printf '%s\n' "$got") | head -12
fi

rm -f test/py/imports/mod.scm

echo "== 错误路径（应非零退出且带 [Py] 诊断） =="
for f in test/py/errors/*.py; do
    out=$(timeout 30 "$MAIN" "$f" 2>&1); rc=$?
    if [ $rc -ne 0 ] && printf '%s' "$out" | grep -q '\[Py\]'; then
        echo "PASS $f"; pass=$((pass+1))
    else
        echo "FAIL $f (rc=$rc)"; fail=$((fail+1))
        printf '%s\n' "$out" | head -3
    fi
done

echo
echo "TOTAL PASS: $pass  FAIL: $fail"
[ $fail -eq 0 ]
