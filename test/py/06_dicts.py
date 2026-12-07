def stats(xs):
    d = {"sum": 0, "count": 0, "max": None}
    for x in xs:
        d["sum"] += x
        d["count"] += 1
        if d["max"] is None or x > d["max"]:
            d["max"] = x
    return d

s = stats([3, 1, 4, 1, 5, 9, 2, 6])
print(s["sum"], s["count"], s["max"])
d = {}
d["a"] = 1
d["b"] = d["a"] + 1
print(len(d), d.get("a"), d.get("zz"), d.get("zz", 42))
print("a" in d, "zz" in d)
print(d.pop("a"), len(d), d)
print(d.get("b") + d.get("zz", 0))
