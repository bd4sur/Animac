# 忠实移植自 test/brainfuck.scm —— 简单 Brainfuck 解释器
#
# 与原文一致：使用 (native String) 与 (import List "list.scm")；运行时环境仍是
# “列表 + DP/CP 两个逻辑指针 + 数据区/代码区”的布局，所有列表工具函数仍用
# 应用序 Y 组合子实现（sub-L/sub-R/list-catenate/ret-index/pass-index 原样保留），
# 指令语义（+ - > < . [ ]）与调试输出逐步对应。
#
# 必要适配：
#   1. 原文 bf-interpreter 是尾递归（尾调用优化）；Python 无 TCO，改为 while 循环，
#      每步仍是 (step env)，结果与调试输出位置不变。
#   2. (car/cdr/cons/list-set/List.ref) 写作 list 下标/切片/拼接；Y 组合子写成
#      等价的闭包形式（S(lambda y: x(x)(y))）。
#   3. 变量名 kebab-case → snake_case；#f → False，'() → []。
#      原指令语义函数名 p> / p< / ++ / -- 不能作 Python 标识符，改名为
#      p_gt / p_lt / inc / dec（其余 o / loopl / loopr 保持原名）。
#   4. 原 run 用局部 define 保存 env；这里保持局部变量，另在 run 开头重置全局
#      output_buffer（原文只运行一次，重置不改变输出）。
#   5. ret-index/pass-index 中 flag 的两分支按原文 `(if (== flag 0) cindex (...))`
#      直译为 if/else 两个互斥 return（不写成“提前 return + 尾随 return”的
#      顺序形式；后者曾在某版翻译器上触发内部错误，现版本已修复，但 if/else
#      更贴近原文的条件表达式）。
from animac import *

native(String)

import list as List
# 应用序的Y不动点组合子
def Y(S):
    def inner(x):
        return S(lambda y: x(x)(y))
    return inner(inner)


# 用于测试
output_buffer = ""


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# Brainfuck运行时环境初始化
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

# Brainfuck运行时环境说明
#   BF运行时环境为Scheme列表
#   列表首元素为0位，地址称为index，相当于物理地址
#   index为0、1的两个元素分别是数据指针（DP）和代码指针（CP）
#   index从2开始的部分是数据区和代码区，相对于index=2的元素的偏移量为offset
#   DP和CP保存的都是offset，即index-2
#   数据区默认值为0，代码区存储指令的ASCII码
#   代码以空格结束

# 环境构建
def env_constructer(dp_init, cp_init, code_str):
    def iter_fn(iter):
        if iter == 0:
            return [dp_init] + env_constructer(dp_init, cp_init, code_str)(iter + 1)
        elif iter == 1:
            return [cp_init] + env_constructer(dp_init, cp_init, code_str)(iter + 1)
        elif iter <= (1 + cp_init):
            return [0] + env_constructer(dp_init, cp_init, code_str)(iter + 1)
        elif iter > ((cp_init + String.length(code_str)) + 1):
            return []
        else:
            return [String.charCodeAt(iter - (2 + cp_init), code_str)] + env_constructer(dp_init, cp_init, code_str)(iter + 1)
    return iter_fn


# 环境初始化
def ENV_INIT(dp_init, cp_init, code_str):
    return env_constructer(dp_init, cp_init, code_str)(0)


# 手动设置数据区
def MEM_SET(env, addr, value):
    return list_set(env, (2 + addr), value)


# 打印一行字符串
def printstr(cstr):
    display(cstr)


# 调试输出
def BF_DEBUG(env):
    display("== Brainfuck DEBUG ===================================================")
    newline()
    display(" DP = ")
    display(env[0])
    newline()
    display(" CP = ")
    display(env[1])
    newline()
    display("MEM = ")
    printstr(env[2:])
    newline()
    display("======================================================================")
    newline()


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# 列表工具函数
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

# 左子列表 [0:index)
def sub_L(index, env):
    def S(f):
        def step(e):
            def it(iter):
                if index == iter:
                    return []
                return [List.ref(e, iter)] + f(e)(iter + 1)
            return it
        return step
    return Y(S)(env)(0)


# 右子列表 (index:N]
def sub_R(index, env):
    def S(f):
        def step(e):
            def it(iter):
                if 0 == iter:
                    return e
                return f(e[1:])(iter - 1)
            return it
        return step
    return Y(S)(env)(index + 1)


# 列表连接
def list_catenate(_pre, _post):
    def S(f):
        def step(pre):
            def post_fn(post):
                if len(pre) == 0:
                    return post
                return [pre[0]] + f(pre[1:])(post)
            return post_fn
        return step
    return Y(S)(_pre)(_post)


# 列表置数
def list_set(lst, index, value):
    return list_catenate(sub_L(index, lst),
                         [value] + sub_R(index, lst))


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# 环境访问函数
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

# 计算数据指针的物理地址index
def data_index(env):
    return 2 + env[0]


# 读取当前指针指向的cell值
def read_data(env):
    return List.ref(env, data_index(env))


# 修改当前指针指向的cell值
# 注意：传入单参函数
def modify_data(func, env):
    return list_catenate(sub_L(data_index(env), env),
                         [func(read_data(env))] + sub_R(data_index(env), env))


# 计算程序指针的物理地址index
def code_index(env):
    return 2 + env[1]


# 取CP指向的指令码
def read_code(env):
    return List.ref(env, code_index(env))


# 计算当前指令左侧匹配的“[”指令所在物理地址
def ret_index(env):
    def S(f):
        def step(e):
            def ci(cindex):
                def flag_fn(flag):
                    if List.ref(env, cindex) == 93:
                        return f(e)(cindex - 1)(flag + 1)
                    elif List.ref(env, cindex) == 91:
                        if flag == 0:
                            return cindex
                        else:
                            return f(e)(cindex - 1)(flag - 1)
                    else:
                        return f(e)(cindex - 1)(flag)
                return flag_fn
            return ci
        return step
    return Y(S)(env)(code_index(env) - 1)(0)


# 计算当前指令右侧匹配的“]”指令所在物理地址的后一位
def pass_index(env):
    def S(f):
        def step(e):
            def ci(cindex):
                def flag_fn(flag):
                    if List.ref(env, cindex) == 91:
                        return f(e)(cindex + 1)(flag + 1)
                    elif List.ref(env, cindex) == 93:
                        if flag == 0:
                            return cindex + 1
                        else:
                            return f(e)(cindex + 1)(flag - 1)
                    else:
                        return f(e)(cindex + 1)(flag)
                return flag_fn
            return ci
        return step
    return Y(S)(env)(code_index(env) + 1)(0)


# 修改指令指针（下条指令逻辑地址）
def modify_code_offset(coffset, env):
    return [env[0], coffset] + sub_R(1, env)


# 获取下一条指令的逻辑地址
def next(env):
    return 1 + env[1]


# CP加一
def cp_pp(env):
    return modify_code_offset(1 + env[1], env)


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# 指令语义
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

def p_gt(env):
    return cp_pp([env[0] + 1] + env[1:])


def p_lt(env):
    return cp_pp([env[0] - 1] + env[1:])


def inc(env):
    return cp_pp(modify_data(lambda x: x + 1, env))


def dec(env):
    return cp_pp(modify_data(lambda x: x - 1, env))


# .
def o(env):
    global output_buffer
    ch = String.fromCharCode(read_data(env))
    output_buffer = String.concat(output_buffer, ch)
    display(ch)
    return cp_pp(env)


# ,暂不实现

# [
def loopl(env):
    if 0 == read_data(env):
        return modify_code_offset(pass_index(env) - 2, env)  # 直接跳出
    return cp_pp(env)  # 下条指令


# ]
def loopr(env):
    return modify_code_offset(ret_index(env) - 2, env)


# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
# 解释器主体
# ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

# 单步执行：执行当前CP指向的指令
def step(env):
    if read_code(env) == 43:      # +
        return inc(env)
    elif read_code(env) == 45:    # -
        return dec(env)
    elif read_code(env) == 62:    # >
        return p_gt(env)
    elif read_code(env) == 60:    # <
        return p_lt(env)
    elif read_code(env) == 46:    # .
        return o(env)
    elif read_code(env) == 44:    # ,
        return p_gt(env)          # 暂未实现
    elif read_code(env) == 91:    # [
        return loopl(env)
    elif read_code(env) == 93:    # ]
        return loopr(env)
    return env                      # 未知指令，不执行任何动作


bf_pass = 0
bf_fail = 0


def bf_check(ok, name):
    global bf_pass, bf_fail
    if ok:
        bf_pass += 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        bf_fail += 1
        display("❌ FAIL ")
        display(name)
        newline()


def bf_summary():
    display("PASS: ")
    display(bf_pass)
    display("  FAIL: ")
    display(bf_fail)
    newline()


# 主循环；原为尾递归，Python 无 TCO，改为 while（见文件头适配 1）
def bf_interpreter(env, cnt):
    while not (read_code(env) == String.charCodeAt(0, " ")):
        env = step(env)
        cnt = cnt + 1
    BF_DEBUG(env)
    display("iteration steps = ")
    display(cnt)
    newline()


# 设置环境并开始解释执行
def run():
    global bf_pass, bf_fail, output_buffer
    bf_pass = 0
    bf_fail = 0
    output_buffer = ""

    display("本测试用例是Brainfuck的Scheme实现。")
    newline()
    display("出于学习研究目的，所有递归全部使用Y组合子实现，可能需要数十秒或者更长的时间才能执行完毕。")
    newline()
    display("预期输出：Hello World!")
    newline()
    env = False
    env = ENV_INIT(0, 20, "++++++++[>++++[>++>+++>+++>+<<<<-]>+>+>->>+[<]<-]>>.>---.+++++++..+++.>>.<-.<.+++.------.--------.>>+.>++. ")
    bf_interpreter(env, 0)
    newline()

    bf_check("Hello World!\n" == output_buffer, "brainfuck")
    bf_summary()

    newline()


if __name__ == "__main__":
    run()
