!!ARBfp1.0
#var sampler2D tex :  : texunit 0 : -1 : 1
#var sampler2D lmap :  : texunit 1 : -1 : 1
TEMP R0, R1;
TEX R0, fragment.texcoord[0], texture[0], 2D;
TEX R1, fragment.texcoord[3], texture[1], 2D;
MUL R0.rgb, R0, R1;
MUL R0, R0, fragment.color.primary;
LRP result.color.rgb, fragment.texcoord[1].x, fragment.texcoord[2], R0;
MOV result.color.a, R0.a;
END
