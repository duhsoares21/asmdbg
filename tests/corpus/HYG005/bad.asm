bits 64
global inspect
section .text
inspect:
    .continue                               ; EXPECT: HYG005
    ret
