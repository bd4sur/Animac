;; 用 Scheme 控制路由器上的LED使其闪烁
;; 说明：真实 LED 写入依赖宿主 /sys 路径，属于环境相关行为；本用例断言
;;       可确定性校验的部分（电平字符串转换、计数与循环推进），并在
;;       若干次翻转后退出，避免无限运行。

(native File)
(native System)

(define Delay
    (lambda (countdown)
        (if (== countdown 0)
            #f
            (Delay (- countdown 1)))))

(define ToStr
    (lambda (num01)
    (cond ((== num01 0) "0")
          ((== num01 1) "1")
          (else "1"))))

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define bl_pass 0)
(define bl_fail 0)
(define bl_ck
  (lambda (ok name expected actual)
    (if ok
        (begin (set! bl_pass (+ bl_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! bl_fail (+ bl_fail 1))
               (display "❌ FAIL ") (display name)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define bl_summary
  (lambda ()
    (display "PASS: ") (display bl_pass) (display "  FAIL: ") (display bl_fail) (newline)))

(define counter 0)

(define Blink
  (lambda () {
      ;; 真实硬件写：仅 ESP32 宿主注册了 File.writeStringSync，桌面宿主会报
      ;; “未找到 native 函数”。为让本用例可在所有宿主上做断言回归，此处默认
      ;; 跳过实际写 LED；需要验证硬件时可解除下一行注释。
      ;; (File.writeStringSync "/sys/devices/platform/leds/leds/yellow:network/brightness" (ToStr (mod counter 2)) "w")
      (display (ToStr (mod counter 2)))
      (set! counter (+ counter 1))
      (if (>= counter 3)
          (begin
            (newline)
            (bl_ck (== counter 3) "blink-iterations" 3 counter)
            (bl_summary)
            (System.exit))
          #f)
      (Delay 200)
      (Blink)
  }))

(display "Start blinking...") (newline)

(bl_ck (equal? (ToStr 0) "0") "to-str-0" "0" (ToStr 0))
(bl_ck (equal? (ToStr 1) "1") "to-str-1" "1" (ToStr 1))
(bl_ck (equal? (ToStr 2) "1") "to-str-other" "1" (ToStr 2))

(Blink)
