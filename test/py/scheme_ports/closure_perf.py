# 忠实移植自 test/closure_perf.scm —— 复刻 sky3 成本结构（闭包帧 / 槽位寻址）
#
# 与原文一致：rsi / march / shade / render 的逐函数算法、全部中间量
# (a b c … ll) 与三层嵌套循环完全保留；native 使用与原文相同：(native Math) 的
# Math.sqrt / Math.exp。
#
# 适配（逐条）：
# 1. 原文只有一处输出 `(display (render 600))`，直接打印浮点（Animac 用 %g）。
#    按仓库约定“禁止直接输出浮点”，改为打印 Math.round(render 600)（整数），
#    浮点只用于断言里的阈值比较，不进入输出。
# 2. 原文没有时间基准（第 1 行注释只是在描述“成本结构”），因此没有计时段要删；
#    cp-ck 断言（|render N - 期望| < 0.001）保留，作为唯一断言。
# 3. 规模 600 → 60。Py-A 的 `+`/`<` 要经前奏的 %p_add/%p_lt 类型分派，单次
#    render(600) 在 ./main 下约 40 s；原文共调用 render 三次，60 约为 4 s/次，
#    三处合计仍在 30 s 回归超时内。算法、嵌套层数、调用次数都不变，
#    只把 n 换成较小值，并把断言期望值改为 render(60) 的精确值。
from animac import *

native(Math)

PI = 3.141592653589793


def phase_r(mu):
    return 0.5 * (1.0 - mu)


def phase_m(mu):
    return 0.5 * (1.0 + mu)


def hdr_map(x):
    return x * x


def rsi(px, py, pz, dx, dy, dz):
    t = 0.0
    qx = 0.0
    qy = 0.0
    qz = 0.0
    r2 = 0.0
    w = 0.0
    k = 0.0
    s = 0.0
    acc = 0.0
    i = 0
    i = 0
    while i < 8:
        t = 0.125 * (i + 1.0)
        qx = px + dx * t
        qy = py + dy * t
        qz = pz + dz * t
        r2 = qx * qx + qy * qy + qz * qz
        w = Math.sqrt(r2)
        k = w - 6360.0
        s = Math.exp(0 - 0.001 * (k * k)) * Math.sqrt(1.0 + 0.01 * (k * k))
        acc = acc + s
        i = i + 1
    return acc


def march(ox, oy, oz, dx, dy, dz):
    mu = 0.0
    nu = 0.0
    g = 0.0
    acc = 0.0
    nacc = 0.0
    dir = 0
    step = 0.0
    a = 0.0
    b = 0.0
    c = 0.0
    d = 0.0
    e = 0.0
    f = 0.0
    h = 0.0
    j = 0.0
    l = 0.0
    m = 0.0
    n = 0.0
    o = 0.0
    p = 0.0
    q = 0.0
    r = 0.0
    s = 0.0
    u = 0.0
    v = 0.0
    y = 0.0
    z = 0.0
    aa = 0.0
    bb = 0.0
    cc = 0.0
    dd = 0.0
    ee = 0.0
    ff = 0.0
    gg = 0.0
    hh = 0.0
    ii = 0.0
    jj = 0.0
    kk = 0.0
    ll = 0.0
    mu = dx * 0.5 + dy * 0.25
    nu = Math.sqrt(1.0 + mu * mu)
    g = Math.exp(0 - 0.5 * nu) * phase_r(mu)
    dir = 0
    while dir < 9:
        step = 0.11 * (dir + 1)
        a = step * mu
        b = step * nu
        c = a + 0.5
        d = b + 0.5
        e = c * g
        f = d * g
        h = e + f
        j = e - f
        l = h * h
        m = j * j
        n = l + m
        o = l - m
        p = n * 0.125
        q = o * 0.125
        r = p + q
        s = p - q
        u = hdr_map(r) * 0.5
        v = hdr_map(s) * 0.5
        y = u + 0.1
        z = v + 0.1
        aa = y * phase_m(mu)
        bb = z * phase_m(mu)
        cc = aa + bb
        dd = aa - bb
        ee = cc * cc
        ff = dd * dd
        gg = ee + ff
        hh = ee - ff
        ii = gg * 0.25
        jj = hh * 0.25
        kk = ii + jj
        ll = ii - jj
        acc = acc + (kk + rsi(ox, oy, oz, dx, dy, dz))
        nacc = nacc + ll * phase_r(mu)
        dir = dir + 1
    return acc + nacc * 0.5


def shade(px, py, pz):
    acc = 0.0
    k = 0
    t = 0.0
    sx = 0.0
    sy = 0.0
    sz = 0.0
    dx = 0.0
    dy = 0.0
    dz = 0.0
    lens = 0.0
    s = 0.0
    v = 0.0
    k = 0
    while k < 3:
        t = 0.33 * (k + 1)
        sx = px * t
        sy = py * t
        sz = pz * t
        dx = sx - 0.5
        dy = sy - 0.5
        dz = sz - 0.5
        lens = Math.sqrt(dx * dx + dy * dy + dz * dz)
        v = march(sx, sy, sz, dx, dy, dz) + 0.25 * march(sx + 1.0, sy, sz, dx, dy, dz)
        s = Math.exp(0 - 0.1 * lens)
        acc = acc + v * s
        k = k + 1
    return acc


def render(n):
    i = 0
    j = 0
    acc = 0.0
    px = 0.0
    py = 0.0
    pz = 0.0
    i = 0
    while i < n:
        j = 0
        while j < 4:
            px = 0.25 + i * 0.001
            py = 0.5 + j * 0.01
            pz = PI * 0.5
            acc = acc + shade(px, py, pz)
            j = j + 1
        i = i + 1
    return acc


cp_pass = 0
cp_fail = 0


def cp_ck(ok, name, expected, actual):
    global cp_pass, cp_fail
    if ok:
        cp_pass = cp_pass + 1
        display("✅ PASS ")
        display(name)
        newline()
    else:
        cp_fail = cp_fail + 1
        display("❌ FAIL ")
        display(name)
        display("  expected=")
        display(expected)
        display(" actual=")
        display(actual)
        newline()


def run():
    global cp_pass, cp_fail
    cp_pass = 0
    cp_fail = 0
    # 原文：(display (render 600)) —— 直接打印浮点；这里先取整再输出（适配 1）
    display(Math.round(render(60)))
    newline()
    cp_ck(Math.abs(render(60) - 25.009534) < 0.001, "closure-perf-result", 25.009534, render(60))
    display("PASS: ")
    display(cp_pass)
    display("  FAIL: ")
    display(cp_fail)
    newline()


if __name__ == "__main__":
    run()
