# 忠实移植自 test/haruhi.scm
# 原文只定义 ep1 / ep2 两个 (lambda () ...) 显示函数：没有 run、没有调用、没有断言。
# 为了让 testall_py.sh 能直接执行本文件，这里补一个 run()（仅依次调用两个 episode），
# 字符串内容与原文逐字节相同；不新增任何断言/PASS-FAIL 汇总。
from animac import *


def ep1():
    display("五月黄金周后第一天，阿虚主动搭话，说到发型，凉宫表示自己好像见过阿虚，第二天剪成短发\n")
    display("找到部室和长门，抓到396，确定社团名称：SOS团\n")
    display("找到部室和长门，抓到396，确定社团名称：SOS团\n")


def ep2():
    display("去电脑社抢电脑；阿虚开始做网站；长门借阿虚海伯利安的陨落；396扮兔女郎发传单\n")
    display("找到部室和长门，抓到396，确定社团名称：SOS团\n")
    display("找到部室和长门，抓到396，确定社团名称：SOS团\n")


def run():
    ep1()
    ep2()


if __name__ == "__main__":
    run()
