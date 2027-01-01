!!ARBfp1.0
#var sampler2D tex :  : texunit 0 : -1 : 1
TEMP R0;
TEX R0, fragment.texcoord[0], texture[0], 2D;
MUL result.color, R0, fragment.color.primary;
END
