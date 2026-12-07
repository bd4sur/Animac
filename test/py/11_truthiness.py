def t(v):
    if v:
        return "T"
    return "F"

print(t(0), t(1), t(""), t("x"), t([]), t([0]), t(None), t(False), t(True))
print(t({}), t({"a": 1}))

def f():
    pass

print(f() is None)
x = 1
if x:
    print("x truthy")
if not 0:
    print("0 falsy")
