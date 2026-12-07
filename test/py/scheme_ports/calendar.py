# 忠实移植自 test/calendar.scm（打印某年某月的日历）
# 原文没有 (native ...) 也没有 (import ...)，全部是纯整数算法，
# 因此这里只保留原递归结构与 mod 调用，不引入任何本地库。
from animac import *


def get_value_iter(lst, i, counter):
    if counter == i:
        return lst[0]
    return get_value_iter(lst[1:], i, counter + 1)


def get_value(lst, i):
    return get_value_iter(lst, i, 0)


def is_leap_year(year):
    if mod(year, 4) == 0 and not mod(year, 100) == 0:
        return True
    if mod(year, 400) == 0:
        return True
    return False


def days_of_month(year, month):
    if month < 1:
        return 0
    if month > 12:
        return 0
    if is_leap_year(year):
        return get_value([0, 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31], month)
    return get_value([0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31], month)


def days_of_year(year):
    if is_leap_year(year):
        return 366
    return 365


# 某月某日是某年的第几天
def day_count(year, month, day):
    if month == 0:
        return day
    return days_of_month(year, month - 1) + day_count(year, month - 1, day)


# 计算两个日期之间的日数差
def day_diff(y1, m1, d1, y2, m2, d2):
    if y1 == y2:
        return day_count(y2, m2, d2) - day_count(y1, m1, d1)
    return days_of_year(y2 - 1) + day_diff(y1, m1, d1, y2 - 1, m2, d2)


# 计算某日的星期数
def get_week(year, month, day):
    wk = mod(day_diff(2017, 1, 1, year, month, day), 7)
    if wk == 0:
        return 7
    return wk


# 格式输出
def print_iter(year, month, iter, blank_flag):
    if iter >= get_week(year, month, 1) + days_of_month(year, month):
        newline()  # 月末结束
    elif iter < get_week(year, month, 1):
        display("   ")
        print_iter(year, month, iter + 1, blank_flag)  # 月初空格
    elif iter - get_week(year, month, 1) < 9 and blank_flag == 0:
        display(" ")
        print_iter(year, month, iter, 1)
    elif mod(iter, 7) == 0:
        display(1 + (iter - get_week(year, month, 1)))
        newline()  # 行末换行
        print_iter(year, month, iter + 1, 0)
    else:
        display(1 + (iter - get_week(year, month, 1)))
        display(" ")
        print_iter(year, month, iter + 1, 0)


def print_calendar(year, month):
    print_iter(year, month, 1, 0)


def Calendar(year, month):
    display("Animac测试用例：日历")
    newline()
    display(year)
    display("年")
    display(month)
    display("月")
    newline()
    display("====================")
    newline()
    display("Mo Tu We Th Fr Sa Su")
    newline()
    display("====================")
    newline()
    print_calendar(year, month)
    display("====================")
    newline()
    newline()


# 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
cal_pass = 0
cal_fail = 0


def cal_check(ok, name, expected, actual):
    global cal_pass, cal_fail
    if ok:
        cal_pass += 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        cal_fail += 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def cal_summary():
    display("PASS: ")
    display(cal_pass)
    display("  FAIL: ")
    display(cal_fail)
    newline()


def run():
    global cal_pass, cal_fail
    cal_pass = 0
    cal_fail = 0
    Calendar(2026, 7)
    # 日历核心逻辑断言（2026-07-01 为周三；2026-07 共 31 天；闰年 2 月 29 天）
    cal_check(get_week(2026, 7, 1) == 3, "get-week-2026-07-01", 3, get_week(2026, 7, 1))
    cal_check(days_of_month(2026, 7) == 31, "days-of-month-2026-07", 31,
              days_of_month(2026, 7))
    cal_check(days_of_month(2024, 2) == 29, "leap-year-2024-02", 29,
              days_of_month(2024, 2))
    cal_check(days_of_month(2025, 2) == 28, "non-leap-2025-02", 28,
              days_of_month(2025, 2))
    cal_summary()


if __name__ == "__main__":
    run()
