def find(grid):
    for row in grid:
        for x in row:
            if x == 0:
                break
            if x < 0:
                return x
    return 0

def first_even(xs):
    for x in xs:
        if x % 2 == 0:
            return x
    return None

def count_evens(xs):
    n = 0
    for x in xs:
        if x % 2 != 0:
            continue
        if x > 100:
            return -1
        n += 1
    return n

print(find([[1, 2], [3, 0, -9], [5]]))
print(find([[1, 2], [3, -9]]))
print(first_even([1, 3, 4, 5]))
print(first_even([1, 3]))
print(count_evens([1, 2, 3, 4, 200, 6]))
print(count_evens([1, 3, 5]))
