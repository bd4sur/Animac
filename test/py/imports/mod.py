count = 0

def inc():
    global count
    count += 1
    return count

def add(a, b):
    return a + b

def length(x):
    return len(x)

if __name__ == "__main__":
    print("module direct run")
