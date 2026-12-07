# 忠实移植自 test/test.scm（汇总运行器）
#
# 原文包含 memstat、异步 sleepsort 与 Coroutine/Generator/Quasiquote 等等待
# call/cc、定时器的用例；Py-A 不支持这些控制特性，故只汇总可移植模块。
# 每个模块自身输出详细的 ✅/❌ 与 PASS/FAIL；本文件额外断言“模块被成功执行”。
from animac import *

native(Math)
native(System)
native(String)

import big_int as BigInt
import brainfuck as BF
import calculator as Calculator
import calendar as Calendar
import cas as CAS
import church_encoding as Church
import factorial as Fac
import fft as FFT
import interpreter as Interpreter
import list as List
import man_or_boy as MoB
import quicksort as QuickSort
import quine as Quine
import shudu as Shudu
import stack_balance as StackBalance
import tls as TheLittleSchemer
ts_pass = 0
ts_fail = 0


def ts_ck(ok, name):
    global ts_pass, ts_fail
    if ok:
        ts_pass += 1
        display("✅ PASS " + name)
        newline()
    else:
        ts_fail += 1
        display("❌ FAIL " + name)
        newline()


def ts_run(name, thunk):
    thunk()
    ts_ck(True, name)


def run():
    global ts_pass, ts_fail
    ts_pass = 0
    ts_fail = 0
    display("灵机一动，Animac！")
    newline()
    newline()

    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("big_int", BigInt.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("brainfuck", BF.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("calculator", Calculator.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("calendar", Calendar.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("cas", CAS.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("church_encoding", Church.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("factorial", Fac.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("fft", FFT.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("interpreter", Interpreter.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("list", List.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("man_or_boy", MoB.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("quicksort", QuickSort.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("quine", Quine.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("shudu", Shudu.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("stack_balance", StackBalance.run)
    display("======================== Animac 测试用例 ========================")
    newline()
    ts_run("tls", TheLittleSchemer.run)
    display("======================== Animac 测试用例 ========================")
    newline()

    display("PASS: " + str(ts_pass) + "  FAIL: " + str(ts_fail))
    newline()


if __name__ == "__main__":
    run()
