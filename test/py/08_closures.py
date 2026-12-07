def counter(start):
    n = start
    def inc():
        nonlocal n
        n += 1
        return n
    return inc

c = counter(5)
print(c(), c(), c())

g = 10
def bump():
    global g
    g = g + 1
bump()
bump()
print(g)

def make_adder(k):
    return lambda x: x + k

add3 = make_adder(3)
print(add3(4), add3(10))
