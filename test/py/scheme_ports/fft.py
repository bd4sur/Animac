# 忠实移植自 test/fft.scm（递归快速傅里叶变换）
# 与原文一致：使用 (native Math) 的 cos/sin/PI，以及 (import List ...) 的 append/concat/map。
from animac import *

native(Math)

import list as List
def sep(x):
    def even(input, even_items, odd_items):
        if len(input) == 0:
            return [even_items, odd_items]
        return odd(input[1:], List.append(input[0], even_items), odd_items)

    def odd(input, even_items, odd_items):
        if len(input) == 0:
            return [even_items, odd_items]
        return even(input[1:], even_items, List.append(input[0], odd_items))

    return even(x, [], [])


def complex_mul(x, y):
    a = x[0]
    b = x[1]
    c = y[0]
    d = y[1]
    return [a * c - b * d, b * c + a * d]


def complex_add(x, y):
    return [x[0] + y[0], x[1] + y[1]]


def complex_sub(x, y):
    return [x[0] - y[0], x[1] - y[1]]


def list_pointwise(op, x, y):
    if len(x) == 0 or len(y) == 0:
        return []
    return [op(x[0], y[0])] + list_pointwise(op, x[1:], y[1:])


def W_nk(N, k):
    return [Math.cos((-2 * (Math.PI() * k)) / N), Math.sin((-2 * (Math.PI() * k)) / N)]


def twiddle_factors(N, iter):
    if iter == N / 2:
        return []
    return [W_nk(N, iter)] + twiddle_factors(N, iter + 1)


def fft(input, N):
    if N == 1:
        return input
    s = sep(input)
    even_dft = fft(s[0], N / 2)
    odd_dft = fft(s[1], N / 2)
    tf = twiddle_factors(N, 0)
    return List.concat(
        list_pointwise(complex_add, even_dft,
                       list_pointwise(complex_mul, odd_dft, tf)),
        list_pointwise(complex_sub, even_dft,
                       list_pointwise(complex_mul, odd_dft, tf)))


def ifft(input, N):
    def cv_conj(cv):
        return List.map(cv, lambda c: [c[0], 0 - c[1]])

    return List.map(
        cv_conj(fft(cv_conj(input), N)),
        lambda x: [x[0] / N, x[1] / N])


fft_pass = 0
fft_fail = 0


def fft_check(ok, name, expected, actual):
    global fft_pass, fft_fail
    if ok:
        fft_pass += 1
        display("✅ PASS " + name)
        newline()
    else:
        fft_fail += 1
        display("❌ FAIL " + name + "  expected=" + str(expected) + " actual=" + str(actual))
        newline()


def run():
    global fft_pass, fft_fail
    fft_pass = 0
    fft_fail = 0
    display("快速傅里叶变换：用于测试数学本地库和列表操作")
    newline()
    expected_fft = [[8, 1], [0, 1], [0, 1], [0, 1], [0, 1], [0, 1], [0, 1], [0, 1]]
    display("FFT期望结果：((8 1) (0 1) (0 1) (0 1) (0 1) (0 1) (0 1) (0 1))")
    newline()
    N = 8
    x = [[1, 1], [1, 0], [1, 0], [1, 0], [1, 0], [1, 0], [1, 0], [1, 0]]
    xx = fft(x, N)
    x2 = ifft(xx, N)
    display("FFT实际结果：")
    display(xx)
    newline()
    expected_ifft = [[1, 1], [1, 0], [1, 0], [1, 0], [1, 0], [1, 0], [1, 0], [1, 0]]
    display("IFFT期望结果：((1 1) (1 0) (1 0) (1 0) (1 0) (1 0) (1 0) (1 0))")
    newline()
    display("IFFT实际结果：")
    display(x2)
    newline()
    newline()
    fft_check(xx == expected_fft, "fft-n8", expected_fft, xx)
    fft_check(x2 == expected_ifft, "ifft-n8", expected_ifft, x2)
    display("PASS: " + str(fft_pass) + "  FAIL: " + str(fft_fail))
    newline()


if __name__ == "__main__":
    run()
