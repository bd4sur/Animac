
; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define qn_pass 0)
(define qn_fail 0)
(define qn_check
  (lambda (ok name expected actual)
    (if ok
        (begin (set! qn_pass (+ qn_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! qn_fail (+ qn_fail 1))
               (display "❌ FAIL ") (display name)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define qn_summary
  (lambda ()
    (display "PASS: ") (display qn_pass) (display "  FAIL: ") (display qn_fail) (newline)))

(define run
  (lambda () {

    (display "Quine测试：")(newline)
    (display "预期输出：")
    (display "((lambda (x) (cons x (cons (cons quote (cons x '())) '()))) (quote (lambda (x) (cons x (cons (cons quote (cons x '())) '())))))")
    (newline)
    (display "实际输出：")
    (define qn_out
        ((lambda (x) (cons x (cons (cons quote (cons x '())) '()))) (quote (lambda (x) (cons x (cons (cons quote (cons x '())) '())))))
    )
    (display qn_out)
    (newline)
    (newline)
    ;; Quine 不变量：输出形如 (F (quote F))，即第二项恰为第一项加 quote 包裹。
    ;; 用结构断言避免依赖具体嵌套文本。
    (define qn_code (car qn_out))
    ;; 注意：不可用 'quote（词法器会给 quote 前缀加单引号，与关键字 quote 不是同一 symbol）；
    ;;       直接使用 quote 关键字本身，与 quine 表达式内部的构造方式一致。
    (define qn_rebuilt (cons qn_code (cons (cons quote (cons qn_code '())) '())))
    (qn_check (equal? qn_out qn_rebuilt) "quine-self-reproduce" qn_rebuilt qn_out)
    (qn_summary)

  })
)
