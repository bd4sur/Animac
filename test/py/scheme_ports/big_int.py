# 忠实移植自 test/big_int.scm —— 基于离散傅里叶变换的大整数乘法
# 与原文一致：使用 (native String)/(native Math)、(import List ...)/(import FFT ...)，
# 保留 fft_len / numstr_to_complex_vector / complex_vector_to_numstr /
# trim_leading_zeros / big_int_multiply 的原算法。
from animac import *

native(String)
native(Math)

import list as List
import fft as FFT
charcode_of_zero = String.charCodeAt(0, "0")


def fft_len(str1, str2):
    str1len = String.length(str1)
    str2len = String.length(str2)
    maxlen = 2 * (str1len if str1len > str2len else str2len)
    loglen = Math.round(Math.log2(maxlen))
    if mod(loglen, 2) == 0:
        return pow(2, 2 + loglen)
    return pow(2, 1 + loglen)


def numstr_to_complex_vector(numstr, fftlen):
    numlen = String.length(numstr)
    complex_vector = []

    def iter(pos):
        nonlocal complex_vector
        if pos == fftlen:
            return complex_vector
        if pos >= numlen and pos < fftlen:
            complex_vector = List.append([0, 0], complex_vector)
        else:
            charcode = String.charCodeAt(numlen - pos - 1, numstr)
            digit = charcode - charcode_of_zero
            complex_vector = List.append([digit, 0], complex_vector)
        return iter(pos + 1)

    return iter(0)


def complex_vector_to_numstr(cv, fftlen):
    numstr = ""
    carry = 0

    def iter(i):
        nonlocal numstr, carry
        if i >= fftlen:
            return numstr
        complex_value = List.ref(cv, i)
        c = carry + Math.round(complex_value[0])
        if c >= 0 and c <= 9:
            numstr = String.concat(String.fromCharCode(c + charcode_of_zero), numstr)
            carry = 0
        else:
            numstr = String.concat(String.fromCharCode(mod(c, 10) + charcode_of_zero), numstr)
            carry = Math.round((c - mod(c, 10)) / 10)
        return iter(i + 1)

    return iter(0)


def trim_leading_zeros(nstr):
    s = ""
    slen = String.length(nstr)

    def iter(i, is_leading):
        nonlocal s
        if i == slen:
            return s
        current_digit = String.charCodeAt(i, nstr) - charcode_of_zero
        if is_leading and current_digit == 0:
            return iter(i + 1, True)
        s = String.concat(s, String.fromCharCode(current_digit + charcode_of_zero))
        return iter(i + 1, False)

    return iter(0, True)


def big_int_multiply(astr, bstr):
    fftlen = fft_len(astr, bstr)
    a_cv = numstr_to_complex_vector(astr, fftlen)
    b_cv = numstr_to_complex_vector(bstr, fftlen)
    aa_cv = FFT.fft(a_cv, fftlen)
    bb_cv = FFT.fft(b_cv, fftlen)
    cc_cv = FFT.list_pointwise(FFT.complex_mul, aa_cv, bb_cv)
    c_cv = FFT.ifft(cc_cv, fftlen)
    return trim_leading_zeros(complex_vector_to_numstr(c_cv, fftlen))


bi_pass = 0
bi_fail = 0


def bi_check(ok, name):
    global bi_pass, bi_fail
    if ok:
        bi_pass += 1
        display("✅ PASS " + name)
        newline()
    else:
        bi_fail += 1
        display("❌ FAIL " + name)
        newline()


def run():
    global bi_pass, bi_fail
    bi_pass = 0
    bi_fail = 0
    display("基于FFT的大整数乘法")
    newline()
    display("预期结果（直接数字相乘） = ")
    expected = String.atom_to_string(114514 * 1919810)
    display(expected)
    newline()
    display("实际结果（大数乘法算法） = ")
    output = big_int_multiply("114514", "1919810")
    display(output)
    newline()
    bi_check(expected == output, "big_int")
    display("PASS: " + str(bi_pass) + "  FAIL: " + str(bi_fail))
    newline()
    newline()


if __name__ == "__main__":
    run()
