%include "bad/types.inc"                 ; EXPECT: INC001
struc Line
    .a: resb Pt_size
    .b: resb Pt_size
endstruc
