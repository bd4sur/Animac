
; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define fact_pass 0)
(define fact_fail 0)
(define fact_check
  (lambda (ok name expected actual)
    (if ok
        (begin (set! fact_pass (+ fact_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! fact_fail (+ fact_fail 1))
               (display "❌ FAIL ") (display name)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define fact_summary
  (lambda ()
    (display "PASS: ") (display fact_pass) (display "  FAIL: ") (display fact_fail) (newline)))

(define fac_cps
(lambda (cont)
  (cont (lambda (n)
          (lambda (k)
            ((lambda (cont)
               ((lambda (cont)
                  ((lambda (cont) (cont (lambda (x y) (lambda (k) (k (== x y)))))) ; 内置相等判断
                   (lambda (node0)
                     ((node0 0 n)
                      (lambda (res) (cont res))))))
                (lambda (p_res)
                  (if p_res
                      ((lambda (cont) (cont 1))
                       cont)
                      ((lambda (cont)
                         ; 以下仅仅是对每个AST节点进行简单的遍历CPST/重命名,并未体现求值顺序，可以理解成并行的
                         ((lambda (cont) (cont (lambda (x y) (lambda (k) (k (* x y)))))) (lambda (node0) ; 内置乘法
                         ( fac_cps                                                       (lambda (node1) ; 递归调用(重命名后的)
                         ((lambda (cont) (cont (lambda (x y) (lambda (k) (k (- x y)))))) (lambda (node2) ; 内置减法
                         ; 从这里开始体现求值顺序,几乎等于是 A-Normal Form
                         ((node2 n 1)    (lambda (res2)
                         ((node1 res2)   (lambda (res1)
                         ((node0 n res1) (lambda (res)
                         ; 最后执行总的continuation
                         ( cont res))))))))))))))
                       cont)))))
             (lambda (m) (k m))))))))


(define fac-count 0)
(define clo-count 0)
(define fac
  (lambda (n cont) (begin
    (set! fac-count (+ fac-count 1))
    (if (== n 0)
        (cont 1)
        (fac (- n 1)
             (lambda (res) (begin
               (set! clo-count (+ clo-count 1))
               (cont (* res n)))))))))


(define sum_iter
  (lambda (n init)
    (if (== n 0)
        init
        (sum_iter (- n 1) (+ n init)))))


(define run
  (lambda () {

    (display "阶乘测试①：真·CPS阶乘")(newline)
    (display "期望结果：3628800")(newline)
    (define fac10 (((fac_cps (lambda (x) x)) 10) (lambda (x) x)))
    (display "实际结果：") (display fac10) (newline)
    (fact_check (== fac10 3628800) "cps-factorial-10" 3628800 fac10)
    (newline)

    (display "阶乘测试②：CPS和set!的结合")(newline)
    (display "5!（期望120）=")
    (define fac5 (fac 5 (lambda (x) x)))
    (display fac5)
    (newline)
    (display "闭包调用次数（期望5）=")
    (display clo-count)
    (newline)
    (display "阶乘递归调用次数（期望6）=")
    (display fac-count)
    (newline)
    (fact_check (== fac5 120) "cps-set-factorial-5" 120 fac5)
    (fact_check (== clo-count 5) "closure-call-count" 5 clo-count)
    (fact_check (== fac-count 6) "recursive-call-count" 6 fac-count)
    (newline)

    (display "尾调用优化测试：大量的尾递归调用")(newline)
    (display "期望结果：5000050000")(newline)
    (display "实际结果：")
    (define sum100k (sum_iter 100000 0))
    (display sum100k)
    (newline)
    (fact_check (== sum100k 5000050000) "tail-recursive-sum-100000" 5000050000 sum100k)
    (newline)

    (display "快速求幂算法：测试cond语句")(newline)
    (display "期望结果：1073741824")(newline)
    (display "实际结果：")
    (define power
      (lambda (base exp init)
        (cond ((== exp 0) init)
              ((== 0 (mod exp 2)) (power (* base base) (/ exp 2) init))
              (else (power base (- exp 1) (* base init))))))
    (define p2_30 (power 2 30 1))
    (display p2_30)
    (newline)
    (newline)
    (fact_check (== p2_30 1073741824) "fast-power-2^30" 1073741824 p2_30)

    (fact_summary)
  })
)
