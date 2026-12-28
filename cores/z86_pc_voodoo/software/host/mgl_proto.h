/* mgl_proto.h - Shared MiniGL-over-Voodoo-FIFO wire protocol
 *
 * Transport: Voodoo BAR0 register byte offset 0x1f0 (MGL_REG_PORT).
 * Unused by SST-1 (fogTable ends at 0x1dc) and unused by vp_reg (0x1e0/0x1e4).
 *
 * Self-framing packet written sequentially as 32-bit dwords to BAR0 + 0x1f0:
 *   Word 0: 0x4D470000u | (opcode & 0xFFFFu)   ("MG" magic in upper 16 bits)
 *   Word 1: payload_dwords                     (count of following u32 words)
 *   Words 2..(2 + payload_dwords - 1): payload dwords
 */
#ifndef MGL_PROTO_H
#define MGL_PROTO_H

#include <stdint.h>

#define MGL_REG_PORT           0x1f0u
#define MGL_MAGIC_HI           0x4D470000u
#define MGL_MAGIC_MASK         0xFFFF0000u
#define MGL_HDR(op)            (MGL_MAGIC_HI | ((uint32_t)(op) & 0xFFFFu))
#define MGL_IS_HDR(w)          (((w) & MGL_MAGIC_MASK) == MGL_MAGIC_HI)
#define MGL_HDR_OP(w)          ((w) & 0xFFFFu)

/* Max payload dwords accepted in one packet (256x256x4 = 262144 bytes = 65536 dwords + hdr;
 * allow up to 512x512x4 = 262144 dwords + 16 header dwords = 262160 dwords). */
#define MGL_MAX_PAYLOAD_DWORDS 262208u

/* Opcodes */
#define MGL_OP_INIT            1u   /* [w, h] */
#define MGL_OP_SWAP            2u   /* [interval] */
#define MGL_OP_VIEWPORT        3u   /* [x, y, w, h] */
#define MGL_OP_CLEAR_COLOR     4u   /* [r_bits, g_bits, b_bits, a_bits] */
#define MGL_OP_CLEAR           5u   /* [mask] */
#define MGL_OP_MATRIX          6u   /* [which (0=MV,1=PROJ,2=TEX), 16 float bits] */
#define MGL_OP_ENABLE          7u   /* [cap, enable_0_or_1] */
#define MGL_OP_BLEND_FUNC      8u   /* [sfactor, dfactor] */
#define MGL_OP_ALPHA_FUNC      9u   /* [func, ref_float_bits] */
#define MGL_OP_DEPTH_FUNC      10u  /* [func] */
#define MGL_OP_DEPTH_MASK      11u  /* [flag] */
#define MGL_OP_DEPTH_RANGE     12u  /* [znear_float_bits, zfar_float_bits] */
#define MGL_OP_CULL_FACE       13u  /* [mode] */
#define MGL_OP_BIND_TEX        14u  /* [unit, tex_id] */
#define MGL_OP_DEL_TEX         15u  /* [n, tex_ids...] */
#define MGL_OP_TEX_PARAM       16u  /* [unit, pname, param_i] */
#define MGL_OP_TEX_ENV         17u  /* [unit, pname, param_i] */
#define MGL_OP_TEX_IMAGE2D     18u  /* [unit, level, internalfmt, w, h, format, type, unpack_align, nbytes, raw_u32...] */
#define MGL_OP_TEX_SUBIMAGE2D  19u  /* [unit, level, xoff, yoff, w, h, format, type, unpack_align, nbytes, raw_u32...] */
#define MGL_OP_DRAW            20u  /* [mode, nverts, verts[nverts]*6: x,y,z,u0,v0,rgba_u32] */
#define MGL_OP_COLOR_MASK      21u  /* [r, g, b, a] */
#define MGL_OP_SCISSOR         22u  /* [x, y, w, h] */
#define MGL_OP_POLYGON_MODE    23u  /* [face, mode] */
#define MGL_OP_SHADE_MODEL     24u  /* [mode] */
#define MGL_OP_ACTIVE_TEX      25u  /* [unit] */
#define MGL_OP_DRAW_MT         26u  /* [mode, nverts, verts[nverts]*8: x,y,z,u0,v0,u1,v1,rgba_u32] */
#define MGL_OP_CLEAR_DEPTH     27u  /* [depth_float_bits] */
#define MGL_OP_FRONT_FACE      28u  /* [mode] */

/* Matrix slot indices for MGL_OP_MATRIX */
#define MGL_MAT_MODELVIEW      0u
#define MGL_MAT_PROJECTION     1u
#define MGL_MAT_TEXTURE        2u

/* OpenGL 1.1 constants (guarded so compatible with both freestanding guest & GLES2 host) */
#ifndef GL_FALSE
#define GL_FALSE 0
#endif
#ifndef GL_TRUE
#define GL_TRUE  1
#endif
#ifndef GL_NO_ERROR
#define GL_NO_ERROR 0
#endif

/* Primitive modes */
#ifndef GL_POINTS
#define GL_POINTS         0x0000
#endif
#ifndef GL_LINES
#define GL_LINES          0x0001
#endif
#ifndef GL_LINE_LOOP
#define GL_LINE_LOOP      0x0002
#endif
#ifndef GL_LINE_STRIP
#define GL_LINE_STRIP     0x0003
#endif
#ifndef GL_TRIANGLES
#define GL_TRIANGLES      0x0004
#endif
#ifndef GL_TRIANGLE_STRIP
#define GL_TRIANGLE_STRIP 0x0005
#endif
#ifndef GL_TRIANGLE_FAN
#define GL_TRIANGLE_FAN   0x0006
#endif
#ifndef GL_QUADS
#define GL_QUADS          0x0007
#endif
#ifndef GL_QUAD_STRIP
#define GL_QUAD_STRIP     0x0008
#endif
#ifndef GL_POLYGON
#define GL_POLYGON        0x0009
#endif

/* Clear masks */
#ifndef GL_DEPTH_BUFFER_BIT
#define GL_DEPTH_BUFFER_BIT   0x00000100
#endif
#ifndef GL_STENCIL_BUFFER_BIT
#define GL_STENCIL_BUFFER_BIT 0x00000400
#endif
#ifndef GL_COLOR_BUFFER_BIT
#define GL_COLOR_BUFFER_BIT   0x00004000
#endif

/* Comparison functions */
#ifndef GL_NEVER
#define GL_NEVER    0x0200
#endif
#ifndef GL_LESS
#define GL_LESS     0x0201
#endif
#ifndef GL_EQUAL
#define GL_EQUAL    0x0202
#endif
#ifndef GL_LEQUAL
#define GL_LEQUAL   0x0203
#endif
#ifndef GL_GREATER
#define GL_GREATER  0x0204
#endif
#ifndef GL_NOTEQUAL
#define GL_NOTEQUAL 0x0205
#endif
#ifndef GL_GEQUAL
#define GL_GEQUAL   0x0206
#endif
#ifndef GL_ALWAYS
#define GL_ALWAYS   0x0207
#endif

/* Blend factors */
#ifndef GL_ZERO
#define GL_ZERO                0
#endif
#ifndef GL_ONE
#define GL_ONE                 1
#endif
#ifndef GL_SRC_COLOR
#define GL_SRC_COLOR           0x0300
#endif
#ifndef GL_ONE_MINUS_SRC_COLOR
#define GL_ONE_MINUS_SRC_COLOR 0x0301
#endif
#ifndef GL_SRC_ALPHA
#define GL_SRC_ALPHA           0x0302
#endif
#ifndef GL_ONE_MINUS_SRC_ALPHA
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#endif
#ifndef GL_DST_ALPHA
#define GL_DST_ALPHA           0x0304
#endif
#ifndef GL_ONE_MINUS_DST_ALPHA
#define GL_ONE_MINUS_DST_ALPHA 0x0305
#endif
#ifndef GL_DST_COLOR
#define GL_DST_COLOR           0x0306
#endif
#ifndef GL_ONE_MINUS_DST_COLOR
#define GL_ONE_MINUS_DST_COLOR 0x0307
#endif
#ifndef GL_SRC_ALPHA_SATURATE
#define GL_SRC_ALPHA_SATURATE  0x0308
#endif

/* Enable / disable capabilities */
#ifndef GL_CULL_FACE
#define GL_CULL_FACE    0x0B44
#endif
#ifndef GL_FOG
#define GL_FOG          0x0B60
#endif
#ifndef GL_DEPTH_TEST
#define GL_DEPTH_TEST   0x0B71
#endif
#ifndef GL_STENCIL_TEST
#define GL_STENCIL_TEST 0x0B90
#endif
#ifndef GL_ALPHA_TEST
#define GL_ALPHA_TEST   0x0BC0
#endif
#ifndef GL_DITHER
#define GL_DITHER       0x0BD0
#endif
#ifndef GL_BLEND
#define GL_BLEND        0x0BE2
#endif
#ifndef GL_SCISSOR_TEST
#define GL_SCISSOR_TEST 0x0C11
#endif
#ifndef GL_TEXTURE_2D
#define GL_TEXTURE_2D   0x0DE1
#endif

/* Faces, winding, polygon mode, shade model */
#ifndef GL_FRONT
#define GL_FRONT          0x0404
#endif
#ifndef GL_BACK
#define GL_BACK           0x0405
#endif
#ifndef GL_FRONT_AND_BACK
#define GL_FRONT_AND_BACK 0x0408
#endif
#ifndef GL_CW
#define GL_CW             0x0900
#endif
#ifndef GL_CCW
#define GL_CCW            0x0901
#endif
#ifndef GL_POINT
#define GL_POINT          0x1B00
#endif
#ifndef GL_LINE
#define GL_LINE           0x1B01
#endif
#ifndef GL_FILL
#define GL_FILL           0x1B02
#endif
#ifndef GL_FLAT
#define GL_FLAT           0x1D00
#endif
#ifndef GL_SMOOTH
#define GL_SMOOTH         0x1D01
#endif

/* Matrix modes and state queries */
#ifndef GL_MODELVIEW
#define GL_MODELVIEW           0x1700
#endif
#ifndef GL_PROJECTION
#define GL_PROJECTION          0x1701
#endif
#ifndef GL_TEXTURE
#define GL_TEXTURE             0x1702
#endif
#ifndef GL_VIEWPORT
#define GL_VIEWPORT            0x0BA2
#endif
#ifndef GL_MODELVIEW_MATRIX
#define GL_MODELVIEW_MATRIX    0x0BA6
#endif
#ifndef GL_PROJECTION_MATRIX
#define GL_PROJECTION_MATRIX   0x0BA7
#endif
#ifndef GL_TEXTURE_MATRIX
#define GL_TEXTURE_MATRIX      0x0BA8
#endif
#ifndef GL_DEPTH_WRITEMASK
#define GL_DEPTH_WRITEMASK     0x0B72
#endif
#ifndef GL_DEPTH_FUNC
#define GL_DEPTH_FUNC          0x0B74
#endif
#ifndef GL_DEPTH_RANGE
#define GL_DEPTH_RANGE         0x0B70
#endif
#ifndef GL_MATRIX_MODE
#define GL_MATRIX_MODE         0x0BA0
#endif
#ifndef GL_UNPACK_ALIGNMENT
#define GL_UNPACK_ALIGNMENT    0x0CF5
#endif
#ifndef GL_PACK_ALIGNMENT
#define GL_PACK_ALIGNMENT      0x0D05
#endif
#ifndef GL_MAX_TEXTURE_SIZE
#define GL_MAX_TEXTURE_SIZE    0x0D33
#endif
#ifndef GL_MAX_TEXTURE_UNITS_ARB
#define GL_MAX_TEXTURE_UNITS_ARB 0x84E2
#endif
#ifndef GL_RED_BITS
#define GL_RED_BITS            0x0D52
#endif
#ifndef GL_GREEN_BITS
#define GL_GREEN_BITS          0x0D53
#endif
#ifndef GL_BLUE_BITS
#define GL_BLUE_BITS           0x0D54
#endif
#ifndef GL_ALPHA_BITS
#define GL_ALPHA_BITS          0x0D55
#endif
#ifndef GL_DEPTH_BITS
#define GL_DEPTH_BITS          0x0D56
#endif
#ifndef GL_STENCIL_BITS
#define GL_STENCIL_BITS        0x0D57
#endif

/* Strings */
#ifndef GL_VENDOR
#define GL_VENDOR     0x1F00
#endif
#ifndef GL_RENDERER
#define GL_RENDERER   0x1F01
#endif
#ifndef GL_VERSION
#define GL_VERSION    0x1F02
#endif
#ifndef GL_EXTENSIONS
#define GL_EXTENSIONS 0x1F03
#endif

/* Texture env & params */
#ifndef GL_ADD
#define GL_ADD                    0x0104
#endif
#ifndef GL_REPLACE
#define GL_REPLACE                0x1E01
#endif
#ifndef GL_MODULATE
#define GL_MODULATE               0x2100
#endif
#ifndef GL_DECAL
#define GL_DECAL                  0x2101
#endif
#ifndef GL_TEXTURE_ENV_MODE
#define GL_TEXTURE_ENV_MODE       0x2200
#endif
#ifndef GL_TEXTURE_ENV_COLOR
#define GL_TEXTURE_ENV_COLOR      0x2201
#endif
#ifndef GL_TEXTURE_ENV
#define GL_TEXTURE_ENV            0x2300
#endif
#ifndef GL_NEAREST
#define GL_NEAREST                0x2600
#endif
#ifndef GL_LINEAR
#define GL_LINEAR                 0x2601
#endif
#ifndef GL_NEAREST_MIPMAP_NEAREST
#define GL_NEAREST_MIPMAP_NEAREST 0x2700
#endif
#ifndef GL_LINEAR_MIPMAP_NEAREST
#define GL_LINEAR_MIPMAP_NEAREST  0x2701
#endif
#ifndef GL_NEAREST_MIPMAP_LINEAR
#define GL_NEAREST_MIPMAP_LINEAR  0x2702
#endif
#ifndef GL_LINEAR_MIPMAP_LINEAR
#define GL_LINEAR_MIPMAP_LINEAR   0x2703
#endif
#ifndef GL_TEXTURE_MAG_FILTER
#define GL_TEXTURE_MAG_FILTER     0x2800
#endif
#ifndef GL_TEXTURE_MIN_FILTER
#define GL_TEXTURE_MIN_FILTER     0x2801
#endif
#ifndef GL_TEXTURE_WRAP_S
#define GL_TEXTURE_WRAP_S         0x2802
#endif
#ifndef GL_TEXTURE_WRAP_T
#define GL_TEXTURE_WRAP_T         0x2803
#endif
#ifndef GL_CLAMP
#define GL_CLAMP                  0x2900
#endif
#ifndef GL_REPEAT
#define GL_REPEAT                 0x2901
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE          0x812F
#endif

/* Pixel formats & internal formats */
#ifndef GL_ALPHA
#define GL_ALPHA              0x1906
#endif
#ifndef GL_RGB
#define GL_RGB                0x1907
#endif
#ifndef GL_RGBA
#define GL_RGBA               0x1908
#endif
#ifndef GL_LUMINANCE
#define GL_LUMINANCE          0x1909
#endif
#ifndef GL_LUMINANCE_ALPHA
#define GL_LUMINANCE_ALPHA    0x190A
#endif
#ifndef GL_ALPHA4
#define GL_ALPHA4             0x803B
#endif
#ifndef GL_ALPHA8
#define GL_ALPHA8             0x803C
#endif
#ifndef GL_LUMINANCE4
#define GL_LUMINANCE4         0x803F
#endif
#ifndef GL_LUMINANCE8
#define GL_LUMINANCE8         0x8040
#endif
#ifndef GL_LUMINANCE4_ALPHA4
#define GL_LUMINANCE4_ALPHA4  0x8043
#endif
#ifndef GL_LUMINANCE8_ALPHA8
#define GL_LUMINANCE8_ALPHA8  0x8045
#endif
#ifndef GL_INTENSITY
#define GL_INTENSITY          0x8049
#endif
#ifndef GL_INTENSITY4
#define GL_INTENSITY4         0x804A
#endif
#ifndef GL_INTENSITY8
#define GL_INTENSITY8         0x804B
#endif
#ifndef GL_RGB4
#define GL_RGB4               0x804F
#endif
#ifndef GL_RGB5
#define GL_RGB5               0x8050
#endif
#ifndef GL_RGB8
#define GL_RGB8               0x8051
#endif
#ifndef GL_RGBA2
#define GL_RGBA2              0x8055
#endif
#ifndef GL_RGBA4
#define GL_RGBA4              0x8056
#endif
#ifndef GL_RGB5_A1
#define GL_RGB5_A1            0x8057
#endif
#ifndef GL_RGBA8
#define GL_RGBA8              0x8058
#endif
#ifndef GL_BGR
#define GL_BGR                0x80E0
#endif
#ifndef GL_BGRA
#define GL_BGRA               0x80E1
#endif
#ifndef GL_UNSIGNED_BYTE
#define GL_UNSIGNED_BYTE          0x1401
#endif
#ifndef GL_UNSIGNED_SHORT_4_4_4_4
#define GL_UNSIGNED_SHORT_4_4_4_4 0x8033
#endif
#ifndef GL_UNSIGNED_SHORT_5_5_5_1
#define GL_UNSIGNED_SHORT_5_5_5_1 0x8034
#endif
#ifndef GL_UNSIGNED_SHORT_5_6_5
#define GL_UNSIGNED_SHORT_5_6_5   0x8363
#endif

/* Multitexture units */
#ifndef GL_TEXTURE0_ARB
#define GL_TEXTURE0_ARB       0x84C0
#endif
#ifndef GL_TEXTURE1_ARB
#define GL_TEXTURE1_ARB       0x84C1
#endif

#endif /* MGL_PROTO_H */
