;; 生成器示例
;; 用于演示一等Continuation
;; 说明：本解释器暂时没有将顶级作用域特殊看待，导致捕获Continuation时会同时捕获到后续的generator调用，形成递归。因此引入了判断，使得演示程序能够在10轮递归之内结束。
;; 预期结果：输出1~10

(define count 0)
(define generator #f)
(define g
  (lambda ()
    ((lambda (init)
      (call/cc (lambda (Kont)
                 (set! generator Kont)))
      (set! init (+ init 1))
      (set! count init)
      init) 0)))

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define gen_pass 0)
(define gen_fail 0)
(define gen_check
  (lambda (ok name expected actual)
    (if ok
        (begin (set! gen_pass (+ gen_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! gen_fail (+ gen_fail 1))
               (display "❌ FAIL ") (display name)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define gen_summary
  (lambda ()
    (display "PASS: ") (display gen_pass) (display "  FAIL: ") (display gen_fail) (newline)))

(define run
  (lambda () {

    (display "测试：使用call/cc模拟其他高级语言的生成器。")(newline)
    (display "此用例用来测试call/cc。")(newline)
    (display "期望结果：1 2 3 4 5 6 7 8 9 10")(newline)
    (display "实际结果：")
    (display (g))
    (display " ")
    (if (>= count 10)
        (newline)
        (display (generator 666)))
    (newline)
    (gen_check (== count 10) "generator-1-to-10-count" 10 count)
    (gen_summary)

  })
)
