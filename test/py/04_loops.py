total = 0
for i in range(1, 6):
    total += i
print(total)

out = []
for i in range(10, 0, -3):
    out.append(i)
print(out)

for ch in "abc":
    print(ch)

i = 0
while i < 5:
    i += 1
    if i == 2:
        continue
    if i == 4:
        break
    print(i)

n = 0
for x in [1, 2, 3]:
    for y in [10, 20]:
        if y == 20:
            break
        n += x * y
print(n)

m = 0
for a, b in [(1, 2), (3, 4)]:
    m += a * b
print(m)
