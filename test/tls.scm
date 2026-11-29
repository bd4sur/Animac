;; The Little Schemer 第四章

(define add1 (lambda (n) (+ n 1)))
(define sub1 (lambda (n) (- n 1)))
(define is_zero (lambda (x) (== 0 x)))

(define add (lambda (a b) (if (is_zero b) a (add (add1 a) (sub1 b)))))
(define add_r (lambda (a b) (if (is_zero b) a (add1 (add a (sub1 b))))))

;元组累积
(define addtup (lambda (lst) (cond ((null? lst) 0) (else (add (car lst) (addtup (cdr lst)))))))

;乘法
(define multiply (lambda (a b) (cond ((is_zero b) 0) (else (add a (multiply a (sub1 b)))))))

;向量加法
(define vector_pointwise_add
  (lambda (list1 list2)
    (cond ((or (null? list1) (null? list2)) '())
          (else (cons (add (car list1) (car list2)) (vector_pointwise_add (cdr list1) (cdr list2)))))))

(define lt
  (lambda (a b)
    (cond ((is_zero b) #f)
          ((is_zero a) #t)
          (else (lt (sub1 a) (sub1 b))))))

(define le
  (lambda (a b)
    (cond ((is_zero a) #t)
          ((is_zero b) #f)
          (else (le (sub1 a) (sub1 b))))))

(define gt
  (lambda (a b)
    (cond ((is_zero a) #f)
          ((is_zero b) #t)
          (else (gt (sub1 a) (sub1 b))))))

(define ge
  (lambda (a b)
    (cond ((is_zero b) #t)
          ((is_zero a) #f)
          (else (ge (sub1 a) (sub1 b))))))

;; TODO 这个是应该是关键字
(define eqn
  (lambda (a b)
    (cond ((lt a b) #f)
          ((gt a b) #f)
          (else #t))))

;; TODO 关键字
(define mypow
  (lambda (a b)
    (cond ((is_zero b) 1)
          (else (multiply a (mypow a (sub1 b)))))))

(define div
  (lambda (a b)
    (cond ((< a b) 0)
          (else (add1 (div (- a b) b))))))

(define len
  (lambda (lat)
    (cond ((null? lat) 0)
          (else (add1 (len (cdr lat)))))))

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define tls_pass 0)
(define tls_fail 0)
(define tls_check
  (lambda (ok name expected actual)
    (if ok
        (begin (set! tls_pass (+ tls_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! tls_fail (+ tls_fail 1))
               (display "❌ FAIL ") (display name)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define tls_summary
  (lambda ()
    (display "PASS: ") (display tls_pass) (display "  FAIL: ") (display tls_fail) (newline)))

(define run
  (lambda () {
    (display "简单递归函数测试：来自 The Little Schemer 第四章")(newline)

    (display "期望结果：30 30 550 600 (6 6 6 6 6) 27 5 3 0\n实际结果：")
    (define t_add (add 10 20))
    (define t_add_r (add_r 10 20))
    (define t_addtup (addtup '(10 20 30 40 50 60 70 80 90 100)))
    (define t_mul (multiply 20 30))
    (define t_vpa (vector_pointwise_add '(1 2 3 4 5) '(5 4 3 2 1)))
    (define t_pow (mypow 3 3))
    (define t_div (div 21 4))
    (define t_len1 (len '(1 a 3)))
    (define t_len0 (len '()))
    (display t_add) (display " ")
    (display t_add_r) (display " ")
    (display t_addtup) (display " ")
    (display t_mul) (display " ")
    (display t_vpa) (display " ")
    (display t_pow) (display " ")
    (display t_div) (display " ")
    (display t_len1) (display " ")
    (display t_len0)

    (newline)
    (newline)
    (tls_check (== t_add 30) "add" 30 t_add)
    (tls_check (== t_add_r 30) "add_r" 30 t_add_r)
    (tls_check (== t_addtup 550) "addtup" 550 t_addtup)
    (tls_check (== t_mul 600) "multiply" 600 t_mul)
    (tls_check (equal? t_vpa '(6 6 6 6 6)) "vector_pointwise_add" '(6 6 6 6 6) t_vpa)
    (tls_check (== t_pow 27) "mypow" 27 t_pow)
    (tls_check (== t_div 5) "div" 5 t_div)
    (tls_check (== t_len1 3) "len-nonempty" 3 t_len1)
    (tls_check (== t_len0 0) "len-empty" 0 t_len0)
    (tls_summary)
  })
)
