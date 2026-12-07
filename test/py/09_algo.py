def quicksort(xs):
    if len(xs) <= 1:
        return xs
    pivot = xs[0]
    less = []
    equal = []
    more = []
    for x in xs:
        if x < pivot:
            less.append(x)
        elif x > pivot:
            more.append(x)
        else:
            equal.append(x)
    return quicksort(less) + equal + quicksort(more)

data = [6, -3, 5, 9, -2, 6, 1, 7, -3, 5, 3, 0, 4, -1, 6, 8, 2]
print(quicksort(data))

def sieve(n):
    flags = []
    i = 0
    while i <= n:
        flags.append(True)
        i += 1
    flags[0] = False
    flags[1] = False
    p = 2
    while p * p <= n:
        if flags[p]:
            q = p * p
            while q <= n:
                flags[q] = False
                q += p
        p += 1
    out = []
    j = 0
    while j <= n:
        if flags[j]:
            out.append(j)
        j += 1
    return out

print(sieve(50))

def flatten(rows):
    out = []
    for row in rows:
        for x in row:
            out.append(x)
    return out

print(flatten([[1, 2], [3], [], [4, 5]]))
print(flatten([[1, 2], [3], [], [4, 5]]) == [1, 2, 3, 4, 5])
