;; test_string_atom_to_string.scm —— String.atom_to_string 整数格式化回归用例
;;
;; 回归的问题：src/am_native_String.c 的 uint/int 分支把 am_uint_t/am_int_t
;; 强转为固定 64 位类型，却使用依赖 long 位宽的 %lu/%ld。在 ILP32 目标
;; （如 ESP32-P4）上 long 只有 32 位，格式符与 64 位实参类型不匹配，属于
;; 未定义行为：格式化函数会从错误的变参槽读取，常见表现是任意 uint 都
;; 变成 "21"、int 分支错读为 "23"（两者恰好是 TPV 类型标签的残留值）。
;;
;; 本用例刻意不通过 display 断言结果（display 走另一条格式化路径），而是
;; 直接对 String.atom_to_string 的返回值使用 String.equals，覆盖：
;;   A. uint 分支：0、单位数、位数变化、21（防“碰巧正确”）、42、较大值
;;   B. int 分支：负文字，以及值为正但 TPV 类型仍为 int 的减法结果
;;   C. 连续转换、拼接与列表缓存：结果不能互相污染或被固定为 21
;;   D. float %g 对照：修复整数分支不得改变浮点路径

(native Math)
(native String)

(define sats_pass 0)
(define sats_fail 0)

(define sats_check
  (lambda (name actual expected)
    (if (String.equals actual expected)
        {
          (display "✅ PASS ") (display name) (newline)
          (set! sats_pass (+ sats_pass 1))
        }
        {
          (display "❌ FAIL ") (display name)
          (display "  expected=\"") (display expected)
          (display "\"  actual=\"") (display actual)
          (display "\"") (newline)
          (set! sats_fail (+ sats_fail 1))
        })))

(display "====== A. uint 分支 ======") (newline)

(sats_check "A1  atom_to_string(0)"      (String.atom_to_string 0)      "0")
(sats_check "A2  atom_to_string(1)"      (String.atom_to_string 1)      "1")
(sats_check "A3  atom_to_string(9)"      (String.atom_to_string 9)      "9")
(sats_check "A4  atom_to_string(10)"     (String.atom_to_string 10)     "10")
(sats_check "A5  atom_to_string(21)"     (String.atom_to_string 21)     "21")
(sats_check "A6  atom_to_string(42)"     (String.atom_to_string 42)     "42")
(sats_check "A7  atom_to_string(123456)" (String.atom_to_string 123456) "123456")

(display "====== B. int 分支 ======") (newline)

(sats_check "B1  atom_to_string(-1)"      (String.atom_to_string -1)      "-1")
(sats_check "B2  atom_to_string(-42)"     (String.atom_to_string -42)     "-42")
(sats_check "B3  atom_to_string(-123456)" (String.atom_to_string -123456) "-123456")
;; 两个非负整数相减，结果为正但 TPV 类型是 int（不是 uint）
(sats_check "B4  正值的 int TPV (- 100 42)" (String.atom_to_string (- 100 42)) "58")

(display "====== C. 连续转换、拼接与缓存 ======") (newline)

(define sats_a (String.atom_to_string 1))
(define sats_b (String.atom_to_string 9))

;; 第二次转换不得覆盖第一次的结果
(sats_check "C1  连续转换后 a 仍为 1" sats_a "1")
(sats_check "C2  连续转换后 b 仍为 9" sats_b "9")
(sats_check "C3  拼接 1/9" (String.concat sats_a (String.concat "/" sats_b)) "1/9")
(sats_check "C4  拼接 核4" (String.concat "核" (String.atom_to_string 4)) "核4")

;; 0–9 分别缓存到列表中，制造一批新字符串后逐个校验内容未变
(define sats_cached '())
(define sats_labels '("cached 0" "cached 1" "cached 2" "cached 3" "cached 4"
                      "cached 5" "cached 6" "cached 7" "cached 8" "cached 9"))
(define sats_expected '("0" "1" "2" "3" "4" "5" "6" "7" "8" "9"))

(define sats_i 0)
(while (< sats_i 10) {
  (push sats_cached (String.atom_to_string sats_i))
  (set! sats_i (+ sats_i 1))
})

(define sats_j 0)
(while (< sats_j 2000) {
  (String.concat "garbage-" (String.atom_to_string sats_j))
  (set! sats_j (+ sats_j 1))
})

(set! sats_i 0)
(while (< sats_i 10) {
  (sats_check (get_item sats_labels sats_i)
              (get_item sats_cached sats_i)
              (get_item sats_expected sats_i))
  (set! sats_i (+ sats_i 1))
})

(display "====== D. float %g 对照 ======") (newline)

(sats_check "D1  Math.floor(7.9) -> 7"  (String.atom_to_string (Math.floor 7.9)) "7")
(sats_check "D2  atom_to_string(1.5)"   (String.atom_to_string 1.5)             "1.5")

(display "====== String.atom_to_string 测试结果汇总 ======") (newline)
(display "PASS: ") (display sats_pass) (display "  FAIL: ") (display sats_fail) (newline)
