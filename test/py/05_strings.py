s = " Hello,World "
print(len(s))
print(s.strip())
print(s.upper())
print(s.lower())
print(s.replace("World", "Python"))
print(s.startswith(" Hel"), s.endswith("ld "))
print(s.find("World"), s.find("zzz"))
print("a,b,,c".split(","))
print("-".join(["a", "b", "c"]))
t = "abcdef"
print(t[0], t[-1], t[1:4], t[:3], t[3:], t[-3:])
print("ell" in "hello", "zzz" in "hello")
print(len(""), "" or "empty")
