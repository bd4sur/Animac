def fact(n):
    if n <= 1:
        return 1
    return n * fact(n - 1)

def is_even(n):
    if n == 0:
        return True
    return is_odd(n - 1)

def is_odd(n):
    if n == 0:
        return False
    return is_even(n - 1)

print(fact(10))
print(is_even(10), is_odd(7))

def andor(a, b):
    return a and b
print(andor(0, 5), andor(3, 5), andor("", "x"), andor("a", "b"))
print(0 or 7, "" or "z", None or 1)

def cmp3(a, b, c):
    return a < b < c
print(cmp3(1, 2, 3), cmp3(1, 3, 2))

print(abs(-5), min(3, 7), max(3, 7), sum([1, 2, 3]), any([0, 1]), all([1, 2]))
print(min([3, 1, 4]), max([3, 1, 4]), min("pear", "apple"), max("pear", "apple"))
z = 0
print(None is None, None is not None, z is None)
x = y = 7
print(x, y)
x, y = 1, 2
print(x, y)
i = 0
while True:
    i += 1
    if i > 3:
        break
print(i)
assert 1 == 1
print("after assert")

def no_return(x):
    x + 1
print(no_return(5))
