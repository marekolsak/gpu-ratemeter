/* Copyright 2026 Advanced Micro Devices, Inc.
 * Copyright 2026 Valve Corporation
 * SPDX-License-Identifier: MIT
 */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "shaders_from_files.h"

#define MIN_SIZE           (1 << 16)
#define MAX_SIZE           (1 << 28)
#define SIZE_LSHIFT_STEP   2

#define HIT_WARMUP_SIZE    (4 * 1024 * 1024)
#define MAX_RUNS           256

/* This is the number of columns. */
#define MAX_FB_SETS_LIMITED(max_size)  ((LOG2_POT(max_size) - LOG2_POT(MIN_SIZE)) / SIZE_LSHIFT_STEP + 1)

#define MAX_FB_SETS        MAX_FB_SETS_LIMITED(MAX_SIZE)
#define MAX_RING_SIZE      (MAX_FB_SETS * MAX_SIZE / MIN_SIZE)
#define MAX_DESC_SETS      (5 * MAX_FB_SETS)

#define DEBUG_DUMP_IMAGES  0

#define SQRT_2             1.414213562

enum {
   TEST_CLEAR_FB_THEN_DRAW_SOLID,
   TEST_CLEAR_FB_THEN_DRAW_TEXTURED,
   TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_READ,
   TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL,
   TEST_CLEAR_ATTACHMENTS_THEN_DRAW_SOLID,
   TEST_CLEAR_IMAGE,
   TEST_COPY,
   TEST_BLIT,
   TEST_BLIT_MINIFY_NEAREST,
   TEST_BLIT_MINIFY_LINEAR,
   TEST_BLIT_MAGNIFY_NEAREST,
   TEST_BLIT_MAGNIFY_LINEAR,
   TEST_RESOLVE,
   NUM_TESTS,
};

static const char *test_strings[] = {
   [TEST_CLEAR_FB_THEN_DRAW_SOLID] = "clear_fb_then_draw_solid",
   [TEST_CLEAR_FB_THEN_DRAW_TEXTURED] = "clear_fb_then_draw_textured",
   [TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_READ] = "clear_fb_then_draw_then_transition_read",
   [TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL] = "clear_fb_then_draw_then_transition_general",
   [TEST_CLEAR_ATTACHMENTS_THEN_DRAW_SOLID] = "clear_attachments_then_draw_solid",
   [TEST_CLEAR_IMAGE] = "clear_image",
   [TEST_COPY] = "copy",
   [TEST_BLIT] = "blit",
   [TEST_BLIT_MINIFY_NEAREST] = "blit_minify_nearest",
   [TEST_BLIT_MINIFY_LINEAR] = "blit_minify_linear",
   [TEST_BLIT_MAGNIFY_NEAREST] = "blit_magnify_nearest",
   [TEST_BLIT_MAGNIFY_LINEAR] = "blit_magnify_linear",
   [TEST_RESOLVE] = "resolve",
};

enum {
   LAYOUT_DEFAULT,
   LAYOUT_SRC_LINEAR,
   LAYOUT_DST_LINEAR,
   NUM_LAYOUTS,
};

static const char *layout_strings[] = {
   [LAYOUT_DEFAULT] = "",
   [LAYOUT_SRC_LINEAR] = ".src_linear",
   [LAYOUT_DST_LINEAR] = ".dst_linear",
};

enum {
   LAYER_COUNT_1,
   LAYER_COUNT_8,
   NUM_LAYER_COUNTS,
};

static const unsigned layer_counts[] = {
   [LAYER_COUNT_1] = 1,
   [LAYER_COUNT_8] = 8,
};

enum {
   REGION_FULL,
   REGION_PARTIAL,
   REGION_FULL_YFLIP,
   NUM_REGIONS,
};

static const char *region_strings[] = {
   [REGION_FULL] = ".region_full",
   [REGION_PARTIAL] = ".region_partial",
   [REGION_FULL_YFLIP] = ".region_yflip",
};

enum {
   FILL_BLACK,
   FILL_SOLID,
   FILL_GRADIENT,
   FILL_RANDOM,
   FILL_SMOOTH_64X64_TRIANGLES,
   FILL_SMOOTH_32X32_TRIANGLES,
   FILL_SMOOTH_16X16_TRIANGLES,
   FILL_SMOOTH_8X8_TRIANGLES,
   FILL_SMOOTH_4X4_TRIANGLES,
   FILL_TEXTURED_32X32_TRIANGLES,
   FILL_TEXTURED_16X16_TRIANGLES,
   FILL_TEXTURED_8X8_TRIANGLES,
   FILL_TEXTURED_4X4_TRIANGLES,
   NUM_FILLS,
};

static const char *fill_strings[] = {
   [FILL_BLACK] = "black",
   [FILL_SOLID] = "solid",
   [FILL_GRADIENT] = "gradient",
   [FILL_RANDOM] = "random",
   [FILL_SMOOTH_64X64_TRIANGLES] = "smooth_64x64_tris",
   [FILL_SMOOTH_32X32_TRIANGLES] = "smooth_32x32_tris",
   [FILL_SMOOTH_16X16_TRIANGLES] = "smooth_16x16_tris",
   [FILL_SMOOTH_8X8_TRIANGLES] = "smooth_8x8_tris",
   [FILL_SMOOTH_4X4_TRIANGLES] = "smooth_4x4_tris",
   [FILL_TEXTURED_32X32_TRIANGLES] = "textured_32x32_tris",
   [FILL_TEXTURED_16X16_TRIANGLES] = "textured_16x16_tris",
   [FILL_TEXTURED_8X8_TRIANGLES] = "textured_8x8_tris",
   [FILL_TEXTURED_4X4_TRIANGLES] = "textured_4x4_tris",
};

typedef struct {
   const char *name;
   unsigned num_color_attachments;
   VkFormat color_format;
   VkFormat zs_format;
} test_formats;

static const test_formats formats[] = {
   {"r8",                  1, VK_FORMAT_R8_UNORM},
   {"r16f",                1, VK_FORMAT_R16_SFLOAT},
   {"rgba8",               1, VK_FORMAT_R8G8B8A8_UNORM},
   {"rgba8_d32s8",         1, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT_S8_UINT},
   {"rgba8_d32s8_4mrt",    4, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT_S8_UINT},
   {"rgba16f",             1, VK_FORMAT_R16G16B16A16_SFLOAT},
   {"rgba16f_d32s8",       1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT},
   {"rgba16f_d32s8_4mrt",  4, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT},
   {"rgba32f",             1, VK_FORMAT_R32G32B32A32_SFLOAT},
   {"d32",                 0, 0, VK_FORMAT_D32_SFLOAT},
   {"s8",                  0, 0, VK_FORMAT_S8_UINT},
   {"d32s8",               0, 0, VK_FORMAT_D32_SFLOAT_S8_UINT},
};

typedef struct {
   api_shader *vs_passthrough[2]; /* layered / non-layered variants */
   api_shader *vs_gen_triangles[2]; /* layered / non-layered variants */
   api_shader *fs_gradient[7]; /* output format variants */
   api_shader *fs_random[10]; /* output format variants */
   api_shader *fs_solid[ARRAY_SIZE(formats)];
   api_shader *fs_color_passthrough_fs[ARRAY_SIZE(formats)];
   api_shader *fs_fragpos_texture_fs[ARRAY_SIZE(formats)];

   api_descriptor_set_layout *layout_draw_triangles;
   api_descriptor_set_layout *layout_draw_textured;
   api_descriptor_set *desc_draw_textured;
   api_gfx_pipeline *pipeline_draw_after_clear[MAX_FB_SETS][2]; /* solid / textured */
   api_gfx_pipeline *pipeline_draw_gradient_random[MAX_FB_SETS][2]; /* [random] */
   api_gfx_pipeline *pipeline_draw_triangles[MAX_FB_SETS][2]; /* color passthrough / textured */

   api_buffer *ubo;
   api_descriptor_set *desc_draw_triangles[MAX_DESC_SETS];
   bool reset_desc[MAX_DESC_SETS];

   api_image *random_texture;
   api_sampler *sampler;

   const compiled_regex **shader_param_regexs_vs_quad;
   const compiled_regex **shader_param_regexs_vs_gen_triangles;
   const compiled_regex **shader_param_regexs_fs_mrt;
   const compiled_regex **shader_param_regexs_fs_gradient;
   const compiled_regex **shader_param_regexs_fs_random;
} misc_state;

static api_shader *
get_passthrough_vs(api_context *ctx, misc_state *state, bool layered)
{
   api_shader **vs = &state->vs_passthrough[layered];

   if (*vs)
      return *vs;

   static const char *shader_params[] = {
      [0] = "layered",
   };

   if (!state->shader_param_regexs_vs_quad) {
      state->shader_param_regexs_vs_quad =
         compile_shader_param_regexs(shader_params, ARRAY_SIZE(shader_params));
   }

   replacement_value values[ARRAY_SIZE(shader_params)] = {
      [0] = {.uint64 = layered},
   };

   char source[1000];
   regex_replace(source, sizeof(source), imgbw_quad_vert, state->shader_param_regexs_vs_quad,
                 ARRAY_SIZE(shader_params), values);

   *vs = ctx->create_shader(ctx, source, api_shader_vs);
   return *vs;
}

static api_shader *
get_gen_triangles_vs(api_context *ctx, misc_state *state, bool layered)
{
   api_shader **vs = &state->vs_gen_triangles[layered];

   if (*vs)
      return *vs;

   static const char *shader_params[] = {
      [0] = "layered",
   };

   if (!state->shader_param_regexs_vs_gen_triangles) {
      state->shader_param_regexs_vs_gen_triangles =
         compile_shader_param_regexs(shader_params, ARRAY_SIZE(shader_params));
   }

   replacement_value values[ARRAY_SIZE(shader_params)] = {
      [0] = {.uint64 = layered},
   };

   char source[2400];
   regex_replace(source, sizeof(source), gen_triangles_vert,
                 state->shader_param_regexs_vs_gen_triangles, ARRAY_SIZE(shader_params), values);

   *vs = ctx->create_shader(ctx, source, api_shader_vs);
   return *vs;
}

static api_shader *
get_gradient_fs(api_context *ctx, misc_state *state, VkFormat format)
{
   bool has_color_output = !format_is_depth_or_stencil(format);
   bool has_stencil_output = format_has_stencil(format);
   bool is_sint = has_color_output && format_is_sint(format);
   bool is_integer = has_color_output && format_is_integer(format);
   unsigned chan_size = has_color_output ? get_pixel_size_from_format(format) /
                                           format_get_num_channels(format) : 0;
   const char *gradient, *vec_type;
   unsigned format_index;

   /* This fragment shader code generates the gradient pattern. */
   if (is_integer) {
      if (chan_size == 1) {
         if (is_sint) {
            gradient = "int(gl_FragCoord.x) % 128";
            vec_type = "ivec4";
            format_index = 0;
         } else {
            gradient = "uint(gl_FragCoord.x) % 256";
            vec_type = "uvec4";
            format_index = 1;
         }
      } else if (chan_size >= 2) {
         if (is_sint) {
            gradient = "int(gl_FragCoord.x)";
            vec_type = "ivec4";
            format_index = 2;
         } else {
            gradient = "uint(gl_FragCoord.x)";
            vec_type = "uvec4";
            format_index = 3;
         }
      } else {
         error("invalid chan size");
      }
   } else {
      gradient = "mod(gl_FragCoord.x, 256.0) / 256.0";
      vec_type = "";

      if (has_color_output) {
         vec_type = "vec4";
         format_index = 4;
      } else if (has_stencil_output) {
         format_index = 5;
      } else {
         /* The Z gradient is drawn via VS position.z. */
         assert(format_has_depth(format));
         format_index = 6;
      }
   }

   assert(format_index < ARRAY_SIZE(state->fs_gradient));
   api_shader **fs = &state->fs_gradient[format_index];

   if (*fs)
      return *fs;

   static const char *shader_params[] = {
      [0] = "has_color_output",
      [1] = "has_stencil_output",
      [2] = "vec_type",
      [3] = "gradient",
   };

   if (!state->shader_param_regexs_fs_gradient) {
      state->shader_param_regexs_fs_gradient =
         compile_shader_param_regexs(shader_params, ARRAY_SIZE(shader_params));
   }

   replacement_value values[ARRAY_SIZE(shader_params)] = {
      [0] = {.uint64 = has_color_output},
      [1] = {.uint64 = has_stencil_output},
      [2] = {.string = vec_type},
      [3] = {.string = gradient},
   };

   char source[1000];
   regex_replace(source, sizeof(source), imgbw_gradient_frag, state->shader_param_regexs_fs_gradient,
                 ARRAY_SIZE(shader_params), values);

   *fs = ctx->create_shader(ctx, source, api_shader_fs);
   return *fs;
}

static const char *
get_vec_type(VkFormat format)
{
   return format_is_sint(format) ? "ivec4" : format_is_integer(format) ? "uvec4" : "vec4";
}

static unsigned
get_fs_output_value_multiplier(api_image *cb)
{
   if (!cb || !format_is_integer(cb->format))
      return 1;

   const unsigned bpc = get_pixel_size_from_format(cb->format) / format_get_num_channels(cb->format);
   const unsigned log_bpc = LOG2_POT(bpc);

   static const unsigned uint_multiplier[] = {
      UINT8_MAX,
      UINT16_MAX,
      UINT32_MAX,
   };

   static const unsigned sint_multiplier[] = {
      INT8_MAX,
      INT16_MAX,
      UINT32_MAX,
   };
   assert(log_bpc < 3);

   if (format_is_sint(cb->format))
      return sint_multiplier[log_bpc];
   else
      return uint_multiplier[log_bpc];
}

static api_shader *
get_fs(api_context *ctx, misc_state *state, api_framebuffer *fb, unsigned fb_config_index,
       api_shader **fs, const char *code)
{
   if (*fs)
      return *fs;

   static const char *shader_params[] = {
      [0] = "n",
      [1] = "vec_type0",
      [2] = "vec_type1",
      [3] = "vec_type2",
      [4] = "vec_type3",
      [5] = "0_is_integer",
      [6] = "1_is_integer",
      [7] = "2_is_integer",
      [8] = "3_is_integer",
      [9] = "multiplier0",
      [10] = "multiplier1",
      [11] = "multiplier2",
      [12] = "multiplier3",
   };

   if (!state->shader_param_regexs_fs_mrt) {
      state->shader_param_regexs_fs_mrt =
         compile_shader_param_regexs(shader_params, ARRAY_SIZE(shader_params));
   }

   replacement_value values[ARRAY_SIZE(shader_params)] = {
      [0] = {.uint64 = fb->num_color_attachments},
      [1] = {.string = fb->colorbufs[0] ? get_vec_type(fb->colorbufs[0]->format) : ""},
      [2] = {.string = fb->colorbufs[1] ? get_vec_type(fb->colorbufs[1]->format) : ""},
      [3] = {.string = fb->colorbufs[2] ? get_vec_type(fb->colorbufs[2]->format) : ""},
      [4] = {.string = fb->colorbufs[3] ? get_vec_type(fb->colorbufs[3]->format) : ""},
      [5] = {.uint64 = fb->colorbufs[0] && format_is_integer(fb->colorbufs[0]->format)},
      [6] = {.uint64 = fb->colorbufs[1] && format_is_integer(fb->colorbufs[1]->format)},
      [7] = {.uint64 = fb->colorbufs[2] && format_is_integer(fb->colorbufs[2]->format)},
      [8] = {.uint64 = fb->colorbufs[3] && format_is_integer(fb->colorbufs[3]->format)},
      [9] = {.uint64 = get_fs_output_value_multiplier(fb->colorbufs[0])},
      [10] = {.uint64 = get_fs_output_value_multiplier(fb->colorbufs[1])},
      [11] = {.uint64 = get_fs_output_value_multiplier(fb->colorbufs[2])},
      [12] = {.uint64 = get_fs_output_value_multiplier(fb->colorbufs[3])},
   };

   char source[1000];
   regex_replace(source, sizeof(source), code, state->shader_param_regexs_fs_mrt,
                 ARRAY_SIZE(shader_params), values);

   *fs = ctx->create_shader(ctx, source, api_shader_fs);
   return *fs;
}

static api_shader *
get_solid_color_fs(api_context *ctx, misc_state *state, api_framebuffer *fb, unsigned fb_config_index)
{
   assert(fb_config_index < ARRAY_SIZE(state->fs_solid));

   return get_fs(ctx, state, fb, fb_config_index, &state->fs_solid[fb_config_index], imgbw_solid_frag);
}

static api_shader *
get_color_passthrough_fs(api_context *ctx, misc_state *state, api_framebuffer *fb,
                         unsigned fb_config_index)
{
   assert(fb_config_index < ARRAY_SIZE(state->fs_color_passthrough_fs));

   return get_fs(ctx, state, fb, fb_config_index, &state->fs_color_passthrough_fs[fb_config_index],
                 imgbw_color_passthrough_frag);
}

static api_shader *
get_fragpos_texture_fs(api_context *ctx, misc_state *state, api_framebuffer *fb,
                       unsigned fb_config_index)
{
   assert(fb_config_index < ARRAY_SIZE(state->fs_fragpos_texture_fs));

   return get_fs(ctx, state, fb, fb_config_index, &state->fs_fragpos_texture_fs[fb_config_index],
                 imgbw_fragpos_texture_frag);
}

static api_shader *
get_random_pixel_fs(api_context *ctx, misc_state *state, VkFormat format)
{
   bool has_color_output = !format_is_depth_or_stencil(format);
   bool has_depth_output = format_has_depth(format);
   bool has_stencil_output = format_has_stencil(format);
   bool is_sint = has_color_output && format_is_sint(format);
   bool is_integer = has_color_output && format_is_integer(format);
   unsigned chan_size = has_color_output ? get_pixel_size_from_format(format) /
                                           format_get_num_channels(format) : 0;
   const char *rand_color, *vec_type;
   unsigned format_index;

   /* This fragment shader code generates the gradient pattern. */
   if (is_integer) {
      if (chan_size == 1) {
         if (is_sint) {
            rand_color = "rand_uvec4(seed) >> 25";
            vec_type = "ivec4";
            format_index = 0;
         } else {
            rand_color = "rand_uvec4(seed) >> 24";
            vec_type = "uvec4";
            format_index = 1;
         }
      } else if (chan_size == 2) {
         if (is_sint) {
            rand_color = "rand_uvec4(seed) >> 17";
            vec_type = "ivec4";
            format_index = 2;
         } else {
            rand_color = "rand_uvec4(seed) >> 16";
            vec_type = "uvec4";
            format_index = 3;
         }
      } else if (chan_size == 4) {
         if (is_sint) {
            rand_color = "rand_uvec4(seed) >> 1";
            vec_type = "ivec4";
            format_index = 4;
         } else {
            rand_color = "rand_uvec4(seed)";
            vec_type = "uvec4";
            format_index = 5;
         }
      } else {
         error("invalid chan size");
      }
   } else {
      rand_color = "";
      vec_type = "";

      if (has_color_output) {
         rand_color = "rand_vec4(seed)";
         vec_type = "vec4";
         format_index = 6;
      } else if (has_depth_output && has_stencil_output) {
         format_index = 7;
      } else if (has_stencil_output) {
         format_index = 8;
      } else {
         assert(format_has_depth(format));
         format_index = 9;
      }
   }

   assert(format_index < ARRAY_SIZE(state->fs_random));
   api_shader **fs = &state->fs_random[format_index];

   if (*fs)
      return *fs;

   static const char *shader_params[] = {
      [0] = "has_color_output",
      [1] = "has_depth_output",
      [2] = "has_stencil_output",
      [3] = "vec_type",
      [4] = "expr",
   };

   if (!state->shader_param_regexs_fs_random) {
      state->shader_param_regexs_fs_random =
         compile_shader_param_regexs(shader_params, ARRAY_SIZE(shader_params));
   }

   replacement_value values[ARRAY_SIZE(shader_params)] = {
      [0] = {.uint64 = has_color_output},
      [1] = {.uint64 = has_depth_output},
      [2] = {.uint64 = has_stencil_output},
      [3] = {.string = vec_type},
      [4] = {.string = rand_color},
   };

   char source[2000];
   regex_replace(source, sizeof(source), imgbw_random_frag, state->shader_param_regexs_fs_random,
                 ARRAY_SIZE(shader_params), values);

   *fs = ctx->create_shader(ctx, source, api_shader_fs);
   return *fs;
}

static void
generate_pixels(api_context *ctx, misc_state *state, api_image *image, api_framebuffer *fb,
                api_shader *fs, unsigned set, bool random)
{
   bool layered = image->depth > 1;
   api_shader *vs = get_passthrough_vs(ctx, state, layered);

   api_gfx_pipeline **pipeline =
      &state->pipeline_draw_gradient_random[set][random];

   if (!*pipeline) {
      *pipeline =
         ctx->create_gfx_pipeline(ctx,
                                  &(api_gfx_pipeline_desc){
                                     .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
                                     .vs = vs,
                                     .fs = fs,
                                     .vrs_fragment_size = {1, 1},
                                     .samplemask = ~0,
                                     .colormask = 0xf,
                                     .depth_enabled = true,
                                     .depth_write_enabled = true,
                                     .depth_compare_op = VK_COMPARE_OP_ALWAYS,
                                     /* The FS stencil output should overwrite stencil. */
                                     .stencil_enabled = true,
                                     .stencil_front.passOp = VK_STENCIL_OP_REPLACE,
                                     .stencil_front.compareOp = VK_COMPARE_OP_ALWAYS,
                                     .stencil_front.writeMask = 0xff,
                                     .stencil_back.passOp = VK_STENCIL_OP_REPLACE,
                                     .stencil_back.compareOp = VK_COMPARE_OP_ALWAYS,
                                     .stencil_back.writeMask = 0xff,
                                     .fb = fb,
                                  });
   }

   ctx->bind_gfx_pipeline(ctx, *pipeline);
   ctx->draw(ctx, &(api_draw_desc){.count = 4, .instance_count = layered ? image->depth : 1});
}

static void
set_gradient_pixels(api_context *ctx, misc_state *state, api_image *image, api_framebuffer *fb,
                    unsigned set)
{
   generate_pixels(ctx, state, image, fb, get_gradient_fs(ctx, state, image->format), set, false);
}

static void
set_random_pixels(api_context *ctx, misc_state *state, api_image *image, api_framebuffer *fb,
                  unsigned set)
{
   generate_pixels(ctx, state, image, fb, get_random_pixel_fs(ctx, state, image->format), set, true);
}

static void
draw_solid_or_textured(api_context *ctx, misc_state *state, api_framebuffer *fb, unsigned fb_set,
                       unsigned fb_config_index, bool textured)
{
   api_gfx_pipeline **pipeline = &state->pipeline_draw_after_clear[fb_set][textured];
   bool layered = fb->layers > 1;
   api_shader *vs = get_passthrough_vs(ctx, state, layered);
   api_shader *fs = textured ? get_fragpos_texture_fs(ctx, state, fb, fb_config_index) :
                               get_solid_color_fs(ctx, state, fb, fb_config_index);

   if (!*pipeline) {
      *pipeline = ctx->create_gfx_pipeline(ctx,
                                           &(api_gfx_pipeline_desc){
                                              .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
                                              .desc_set_layout = state->layout_draw_textured,
                                              .vs = vs,
                                              .fs = fs,
                                              .vrs_fragment_size = {1, 1},
                                              .samplemask = ~0,
                                              .colormask = 0xf,
                                              .depth_enabled = true,
                                              .depth_write_enabled = true,
                                              .depth_compare_op = VK_COMPARE_OP_ALWAYS,
                                              .stencil_enabled = true,
                                              .stencil_front.passOp = VK_STENCIL_OP_REPLACE,
                                              .stencil_front.compareOp = VK_COMPARE_OP_ALWAYS,
                                              .stencil_front.writeMask = 0xff,
                                              .stencil_front.reference = 0x89,
                                              .stencil_back.passOp = VK_STENCIL_OP_REPLACE,
                                              .stencil_back.compareOp = VK_COMPARE_OP_ALWAYS,
                                              .stencil_back.writeMask = 0xff,
                                              .stencil_back.reference = 0x89,
                                              .fb = fb,
                                           });
   }

   if (textured)
      ctx->bind_descriptor_set(ctx, state->desc_draw_textured);

   ctx->bind_gfx_pipeline(ctx, *pipeline);
   ctx->draw(ctx, &(api_draw_desc){.count = 4, .instance_count = fb->layers});
}

static void
draw_triangles(api_context *ctx, misc_state *state, bool textured, unsigned triangle_size_index,
               api_framebuffer *fb, unsigned fb_set, unsigned fb_config_index)
{
   static const unsigned triangle_sizes[] = {
      64 * 64,
      32 * 32,
      16 * 16,
      8 * 8,
      4 * 4,
   };
   assert(triangle_size_index < ARRAY_SIZE(triangle_sizes));
   const unsigned pixels_per_triangle = triangle_sizes[triangle_size_index];
   const bool layered = fb->layers > 1;
   api_shader *vs = get_gen_triangles_vs(ctx, state, layered);
   api_shader *fs = textured ? get_fragpos_texture_fs(ctx, state, fb, fb_config_index) :
                               get_color_passthrough_fs(ctx, state, fb, fb_config_index);
   api_gfx_pipeline **pipeline = &state->pipeline_draw_triangles[fb_set][textured];

   if (!state->layout_draw_triangles) {
      state->layout_draw_triangles =
         ctx->create_descriptor_set_layout(ctx, &(api_descriptor_set_layout_desc){
                                              .uniform_buffer[0].array_size = 1,
                                              .combined_image_sampler[0].array_size = 1,
                                              .combined_image_sampler[0].vk_binding = 1,
                                           });
   }

   const unsigned desc_index = triangle_size_index * MAX_FB_SETS + fb_set;
   api_descriptor_set **set = &state->desc_draw_triangles[desc_index];

   if (!*set || state->reset_desc[desc_index]) {
      /* The shader generates equilateral triangles at random positions with the triangle circumradius
       * in X,Y axes as inputs. (X != Y when width != height for aspect correction).
       *
       * An equilateral triangle has:
       *    area = (3 * sqrt(3) / 4) * radius²
       * That implies:
       *    sqrt(4 * area / (3 * sqrt(3))) = radius
       */
      const float radius_pixels = sqrtf(4.f * pixels_per_triangle / (3.f * sqrtf(3.f)));

      const uint32_t vs_uniforms[4] = {
         fui(2.f * radius_pixels / fb->width),
         fui(2.f * radius_pixels / fb->height),
         fb->layers,
      };

      const unsigned ubo_upload_size = MAX2(sizeof(vs_uniforms), ctx->uniform_buffer_alignment);

      if (!state->ubo)
         state->ubo = ctx->create_buffer(ctx, MAX_DESC_SETS * ubo_upload_size, api_heap_device, 0);

      /* Upload the UBO data. */
      unsigned ubo_offset = desc_index * ubo_upload_size;
      assert(ubo_offset + sizeof(vs_uniforms) <= state->ubo->size);
      assert(desc_index < ARRAY_SIZE(state->desc_draw_triangles));

      ctx->upload_buffer_data(ctx, api_queue_gfx, state->ubo, ubo_offset, sizeof(vs_uniforms),
                              vs_uniforms);

      /* Prepare the descriptor set. */
      if (!*set)
         *set = ctx->create_descriptor_set(ctx, state->layout_draw_triangles);

      ctx->set_uniform_buffer_descriptor(ctx, *set, 0, state->ubo, ubo_offset, sizeof(vs_uniforms));
      ctx->set_combined_image_sampler_descriptors(ctx, api_queue_gfx, *set, 0, 1,
                                                  &state->random_texture, &state->sampler);
      state->reset_desc[desc_index] = false;
   }

   /* Create the pipeline. */
   if (!*pipeline) {
      *pipeline = ctx->create_gfx_pipeline(ctx,
                                           &(api_gfx_pipeline_desc){
                                              .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                              .desc_set_layout = state->layout_draw_triangles,
                                              .vs = vs,
                                              .fs = fs,
                                              .vrs_fragment_size = {1, 1},
                                              .samplemask = ~0,
                                              .colormask = 0xf,
                                              .depth_enabled = true,
                                              .depth_write_enabled = true,
                                              .depth_compare_op = VK_COMPARE_OP_ALWAYS,
                                              .fb = fb,
                                           });
   }

   /* Calculate the number of triangles from how much overdraw we want.
    *
    * Due to the random placement of triangles, some areas may stay cleared while others may get
    * triangles on top of each other. overdraw_amount = 2 and 3 leaves about 13.5% and 5% uncovered
    * (e^-2 and e^-3), respectively.
    */
   const double overdraw_amount = 3;
   const double fb_area = (double)fb->width * fb->height * fb->layers;
   const unsigned num_triangles = ceil(overdraw_amount * fb_area / pixels_per_triangle);

   ctx->begin_render_pass(ctx, &(api_render_pass_desc){
                             .fb = fb,
                             .clear = true,
                          });
   ctx->bind_descriptor_set(ctx, *set);
   ctx->bind_gfx_pipeline(ctx, *pipeline);
   ctx->draw(ctx, &(api_draw_desc){.count = num_triangles * 3, .instance_count = 1});
   ctx->end_render_pass(ctx);
}

static bool
is_scaled_blit(unsigned test_index)
{
   return test_index == TEST_BLIT_MINIFY_NEAREST ||
          test_index == TEST_BLIT_MINIFY_LINEAR ||
          test_index == TEST_BLIT_MAGNIFY_NEAREST ||
          test_index == TEST_BLIT_MAGNIFY_LINEAR;
}

static bool
is_blit(unsigned test_index)
{
   return test_index == TEST_BLIT || is_scaled_blit(test_index);
}

static void
verify_content(api_context *ctx, api_image *image, unsigned test_index, unsigned format_index,
               unsigned layout, unsigned fill_option)
{
   if (image->samples == 1) {
      for (unsigned z = 0; z < image->depth; z++) {
         char filename[1024];

         snprintf(filename, sizeof(filename), "%s_%uD_%s_%s_%ux%u_%s_%u.png",
                  test_strings[test_index], image->type + 1, formats[format_index].name,
                  layout_strings[layout], image->width, image->height, fill_strings[fill_option], z);

         ctx->image_write_png(ctx, api_queue_gfx, image, z, filename, true);
      }
   }
}

static bool
is_clear(unsigned test_index)
{
   return test_index == TEST_CLEAR_ATTACHMENTS_THEN_DRAW_SOLID ||
          test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID ||
          test_index == TEST_CLEAR_FB_THEN_DRAW_TEXTURED ||
          test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_READ ||
          test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL ||
          test_index == TEST_CLEAR_IMAGE;
}

static bool
region_always_full(api_context *ctx, unsigned test_index, unsigned layout)
{
   return (is_clear(test_index) && test_index != TEST_CLEAR_ATTACHMENTS_THEN_DRAW_SOLID) ||
          layout == LAYOUT_SRC_LINEAR || layout == LAYOUT_DST_LINEAR ||
          is_scaled_blit(test_index) || ctx->options.queue == api_queue_transfer;
}

static void
get_subtest_name(api_context *ctx, char *out, size_t max_len, unsigned test_index,
                 VkImageType img_type, unsigned format_index, unsigned samples,
                 unsigned layers, bool cache_miss, unsigned layout, unsigned fill_option,
                 unsigned region_option)
{
   bool print_region = !region_always_full(ctx, test_index, layout);
   char str_layers[16];

   if (img_type == VK_IMAGE_TYPE_2D)
      snprintf(str_layers, sizeof(str_layers), ".%ulayers", layers);
   else
      str_layers[0] = 0;

   snprintf(out, max_len, "%s.%ud%s.%s.%us.%s%s.fill_%s%s",
            test_strings[test_index], img_type + 1, str_layers,
            formats[format_index].name, samples, cache_miss ? "miss" : "hit",
            layout_strings[layout], fill_strings[fill_option],
            print_region ? region_strings[region_option] : "");
}

static void
print_table_row(api_context *ctx, unsigned max_size, bool header, unsigned test_index,
                VkImageType img_type, unsigned format_index, unsigned samples,
                unsigned layers, bool cache_miss, unsigned layout, unsigned fill_option,
                unsigned region_option)
{
   const unsigned name_indent = 90;

   if (header) {
      fprintf(ctx->output, "%-*s", name_indent, "Size");

      for (uint64_t size = MIN_SIZE; size <= max_size; size <<= SIZE_LSHIFT_STEP) {
         unsigned shift = size >= (1 << 20) ? 20 : 10;

         fprintf(ctx->output, ",%8u%cB", (unsigned)(size >> shift), shift == 20 ? 'M' : 'K');
      }

      fprintf(ctx->output, "\n");
   } else {
      char subtest[128];

      get_subtest_name(ctx, subtest, sizeof(subtest), test_index, img_type, format_index, samples,
                       layers, cache_miss, layout, fill_option, region_option);
      fprintf(ctx->output, "%s.%-*s",
              ctx->options.name_prefix, (int)(name_indent - strlen(ctx->options.name_prefix) - 1), subtest);
   }
}

static void
transfer_ownership(api_context *ctx, unsigned num_images, api_image **images,
                   api_queue_type src_queue, api_queue_type dst_queue)
{
   if (ctx->options.concurrent_queue_image_ownership_mask)
      return;

   /* Release queue ownership. */
   ctx->begin_cmdbuf(ctx, src_queue);
   ctx->barrier_images(ctx, num_images, images, false, src_queue, dst_queue, 0);
   ctx->end_cmdbuf_and_submit(ctx, api_wait_all_queues, NULL, NULL);

   /* Acquire queue ownership. */
   ctx->begin_cmdbuf(ctx, dst_queue);
   ctx->barrier_images(ctx, num_images, images, false, src_queue, dst_queue, 0);
   ctx->end_cmdbuf_and_submit(ctx, api_wait_all_queues, NULL, NULL);
}

static bool
should_test_fill_and_region(api_context *ctx, unsigned test_index, VkImageType img_type,
                            unsigned format_index, unsigned samples, unsigned src_samples,
                            bool cache_miss, unsigned layers, unsigned layout,
                            unsigned fill_option, unsigned region_option)
{
   /* Skip invalid and unimportant tests. */
   if (fill_option != FILL_SOLID && fill_option != FILL_BLACK && is_clear(test_index))
      return false;

   if (img_type == VK_IMAGE_TYPE_3D && fill_option != FILL_SOLID &&
       fill_option != FILL_RANDOM)
      return false;

   if ((fill_option == FILL_GRADIENT || fill_option >= FILL_SMOOTH_64X64_TRIANGLES) &&
       formats[format_index].zs_format == VK_FORMAT_S8_UINT)
      return false;

   if (formats[format_index].zs_format &&
       fill_option >= FILL_TEXTURED_32X32_TRIANGLES)
      return false;

   if (test_index == TEST_BLIT && fill_option != FILL_RANDOM &&
       fill_option != FILL_SMOOTH_32X32_TRIANGLES &&
       fill_option != FILL_TEXTURED_32X32_TRIANGLES)
      return false;

   /* For color formats with 1 sample, keep only 32x32 triangle fill options.
    * Keep everything for MSAA and Z/S compression since those are affected
    * by geometry density.
    */
   if (src_samples == 1 && !formats[format_index].zs_format &&
       fill_option >= FILL_SMOOTH_64X64_TRIANGLES &&
       fill_option != FILL_SMOOTH_32X32_TRIANGLES &&
       fill_option != FILL_TEXTURED_32X32_TRIANGLES)
      return false;

   if ((layout == LAYOUT_SRC_LINEAR || layout == LAYOUT_DST_LINEAR) &&
       (fill_option == FILL_BLACK || fill_option == FILL_SOLID))
      return false;

   if (region_always_full(ctx, test_index, layout) &&
       region_option != REGION_FULL)
      return false;

   if (region_option == REGION_FULL_YFLIP && (is_clear(test_index) || test_index == TEST_COPY))
      return false;

   /* Check the subtest regex filter. */
   if (ctx->options.regex_subtest_filter) {
      char name[128];
      get_subtest_name(ctx, name, sizeof(name), test_index, img_type, format_index,
                       samples, layers, cache_miss, layout, fill_option,
                       region_option);

      if (!regex_matches(ctx->options.regex_subtest_filter, name))
         return false;
   }

   return true;
}

static const VkClearColorValue black_color_float = {.float32 = {0, 0, 0, 0}};
static const VkClearColorValue solid_color_float = {.float32 = {0.2, 0.3, 0.4, 0.5}};
static const VkClearColorValue black_color_uint = {.uint32 = {0, 0, 0, 0}};
static const VkClearColorValue solid_color_uint = {.uint32 = {23, 45, 89, 107}};

static void
run(api_context *ctx, test_stage stage, unsigned *num_tests,
    api_query_pool *timestamps, unsigned max_size)
{
   if (stage == REPORT)
      print_table_row(ctx, max_size, true, 0, 0, 0, 0, 0, false, 0, 0, 0);

   misc_state *misc_state = calloc(1, sizeof(misc_state[0]));
   atomic_uint num_visited_tests = 0;

   if (stage == RUN) {
      /* Create a random noise texture that will be used to generate a texture-like pattern
       * in the fragment shader.
       */
      const unsigned width = 128;

      misc_state->random_texture =
         ctx->create_image(ctx, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM,
                           width, width, 1, 1, VK_IMAGE_TILING_OPTIMAL,
                           api_heap_device,
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                           VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_LAYOUT_UNDEFINED);

      srand(0x1263c379);

      char *img_data = malloc(width * width * 4);
      for (unsigned y = 0; y < width; y++) {
         for (unsigned x = 0; x < width; x++) {
            char *pix = &img_data[(y * width + x) * 4];

            pix[0] = rand() % 256;
            pix[1] = rand() % 256;
            pix[2] = rand() % 256;
            pix[3] = rand() % 256;
         }
      }

      ctx->upload_image_data(ctx, api_queue_gfx, misc_state->random_texture, 0, width * 4, img_data);
      free(img_data);

      misc_state->sampler = ctx->create_sampler(ctx, &(api_sampler_desc){
                                                   .min_filter = VK_FILTER_LINEAR,
                                                   .mag_filter = VK_FILTER_LINEAR,
                                                   .wrap_u = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                                                   .wrap_v = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                                                });

      /* Initialize the descriptor set for clear_then_draw_textured tests. */
      if (!misc_state->layout_draw_textured) {
         misc_state->layout_draw_textured =
            ctx->create_descriptor_set_layout(ctx, &(api_descriptor_set_layout_desc){
                                                 .combined_image_sampler[0].array_size = 1,
                                                 .combined_image_sampler[0].vk_binding = 1,
                                              });

         misc_state->desc_draw_textured =
            ctx->create_descriptor_set(ctx, misc_state->layout_draw_textured);
         ctx->set_combined_image_sampler_descriptors(ctx, api_queue_gfx,
                                                     misc_state->desc_draw_textured, 0, 1,
                                                     &misc_state->random_texture,
                                                     &misc_state->sampler);
      }
   }

   for (unsigned test_index = 0; test_index < NUM_TESTS; test_index++) {
      for (VkImageType img_type = VK_IMAGE_TYPE_2D; img_type <= VK_IMAGE_TYPE_3D; img_type++) {
         if (img_type != VK_IMAGE_TYPE_2D && is_scaled_blit(test_index))
            continue;

         for (unsigned format_index = 0; format_index < ARRAY_SIZE(formats); format_index++) {
            assert(!formats[format_index].color_format ||
                   format_is_valid(formats[format_index].color_format));
            assert(!formats[format_index].zs_format ||
                   format_is_valid(formats[format_index].zs_format));

            /* Z/S blits can't have linear filtering. */
            if ((test_index == TEST_BLIT_MINIFY_LINEAR || test_index == TEST_BLIT_MAGNIFY_LINEAR) &&
                formats[format_index].zs_format)
               continue;

            if (is_blit(test_index) && formats[format_index].zs_format &&
                format_has_stencil(formats[format_index].zs_format))
               continue;

            if ((test_index == TEST_CLEAR_FB_THEN_DRAW_TEXTURED ||
                 test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL) && formats[format_index].zs_format)
               continue;

            bool multiple_attachments = formats[format_index].num_color_attachments +
                                        !!formats[format_index].zs_format >= 2;

            for (unsigned samples = 1; samples <= 8; samples *= 2) {
               if (formats[format_index].color_format &&
                   !(ctx->fb_format_sample_count_support[formats[format_index].color_format] & samples))
                  continue;

               if (formats[format_index].zs_format &&
                   !(ctx->fb_format_sample_count_support[formats[format_index].zs_format] & samples))
                  continue;

               /* Stencil initialization requires shader stencil export. */
               if (formats[format_index].zs_format && format_has_stencil(formats[format_index].zs_format) &&
                   !ctx->has_shader_stencil_export)
                  continue;

               if ((samples >= 2 && img_type != VK_IMAGE_TYPE_2D) ||
                   ((multiple_attachments || formats[format_index].zs_format) &&
                    img_type == VK_IMAGE_TYPE_3D))
                  continue;

               /* Reject subtests that are illegal on other queues. */
               if (ctx->options.queue != api_queue_gfx) {
                  if (!is_clear(test_index) && test_index != TEST_COPY)
                     continue;

                  /* The compute queue only allows color clears. The transfer queue doesn't allow any clears. */
                  if (is_clear(test_index) &&
                      (test_index != TEST_CLEAR_IMAGE || formats[format_index].zs_format ||
                       ctx->options.queue == api_queue_transfer))
                     continue;

                  /* Only single-sample Z/S copies are allowed. */
                  if (test_index == TEST_COPY && formats[format_index].zs_format && samples != 1)
                     continue;
               }

               for (unsigned cache_miss = 0; cache_miss < 2; cache_miss++) {
                  for (unsigned layer_count_option = 0; layer_count_option < NUM_LAYER_COUNTS;
                      layer_count_option++) {
                     if (layer_count_option != LAYER_COUNT_1 && img_type != VK_IMAGE_TYPE_2D)
                        continue;

                     unsigned layers = layer_counts[layer_count_option];

                     for (unsigned layout = 0; layout < NUM_LAYOUTS; layout++) {
                        /* Skip invalid combinations and unimportant tests. */
                        if (layout != LAYOUT_DEFAULT &&
                            (test_index != TEST_COPY || samples >= 2 || multiple_attachments ||
                             formats[format_index].zs_format))
                           continue;

                        if (multiple_attachments &&
                            (!is_clear(test_index) || test_index == TEST_CLEAR_IMAGE))
                           continue;

                        if (is_blit(test_index)) {
                           if (samples > 1)
                              continue;
                        } else if (test_index == TEST_RESOLVE) {
                           if (img_type != VK_IMAGE_TYPE_2D || samples == 1 ||
                               (formats[format_index].color_format &&
                                format_is_integer(formats[format_index].color_format)) ||
                               (formats[format_index].zs_format &&
                                format_has_stencil(formats[format_index].zs_format)))
                              continue;
                        }

                        const unsigned src_samples = is_clear(test_index) ? 0 : samples;
                        bool match = false;

                        for (unsigned fill_option = 0; fill_option < NUM_FILLS; fill_option++) {
                           for (unsigned region_option = 0; region_option < NUM_REGIONS; region_option++) {
                              if (should_test_fill_and_region(ctx, test_index, img_type, format_index,
                                                              samples, src_samples, cache_miss,
                                                              layers, layout, fill_option,
                                                              region_option)) {
                                 match = true;
                                 break;
                              }
                           }
                           if (match)
                              break;
                        }

                        if (!match)
                           continue;

                        /* Report n/a for unsupported tests. */
                        bool unsupported = false;

                        if ((test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_READ ||
                             test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL) &&
                            (!ctx->has_image_layout_transitions || ctx->options.general))
                           unsupported = true;

                        if ((layout == LAYOUT_SRC_LINEAR || layout == LAYOUT_DST_LINEAR) &&
                            formats[format_index].color_format &&
                            (img_type == VK_IMAGE_TYPE_3D ?
                                 !(ctx->linear3d_fb_format_sample_count_support[formats[format_index].color_format]) :
                                 !(ctx->linear_fb_format_sample_count_support[formats[format_index].color_format])))
                           unsupported = true;

                        if (is_blit(test_index) && (layers != 1 || img_type == VK_IMAGE_TYPE_3D) &&
                            !ctx->has_blit_image_3d)
                           unsupported = true;

                        if (is_blit(test_index) &&
                            !ctx->image_format_blit_support[formats[format_index].color_format ?
                                                               formats[format_index].color_format :
                                                               formats[format_index].zs_format])
                           unsupported = true;

                        if (test_index == TEST_RESOLVE && formats[format_index].zs_format &&
                            !ctx->has_depth_msaa_resolve)
                           unsupported = true;

                        if (test_index == TEST_RESOLVE && layers != 1 && !ctx->has_resolve_image_layers)
                           unsupported = true;

                        /* Layered image initialization and draw require the gl_Layer VS output. */
                        if ((test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID ||
                             test_index == TEST_CLEAR_FB_THEN_DRAW_TEXTURED ||
                             test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_READ ||
                             test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL ||
                             test_index == TEST_CLEAR_ATTACHMENTS_THEN_DRAW_SOLID ||
                             test_index == TEST_COPY ||
                             is_blit(test_index) ||
                             test_index == TEST_RESOLVE) &&
                            (img_type == VK_IMAGE_TYPE_3D || layers > 1) && !ctx->has_vs_tes_layer_output)
                           unsupported = true;

                        if (test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL) {
                           if (formats[format_index].color_format &&
                               !(ctx->storage_image_format_sample_count_support[formats[format_index].color_format] & samples))
                              unsupported = true;

                           if (formats[format_index].zs_format &&
                               !(ctx->storage_image_format_sample_count_support[formats[format_index].zs_format] & samples))
                              unsupported = true;
                        }

                        const unsigned dst_samples = test_index == TEST_RESOLVE ? 1 : samples;
                        const unsigned dst_tiling = layout == LAYOUT_DST_LINEAR ?
                                                       VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL;
                        const unsigned src_tiling = layout == LAYOUT_SRC_LINEAR ?
                                                       VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL;
                        const unsigned bpe_color =
                           formats[format_index].color_format ?
                                 get_pixel_size_from_format(formats[format_index].color_format) : 0;
                        const unsigned bpe_zs =
                           formats[format_index].zs_format ?
                                 get_pixel_size_from_format(formats[format_index].zs_format) : 0;
                        const unsigned bpe = bpe_color * formats[format_index].num_color_attachments + bpe_zs;
                        const unsigned bpe_total = bpe * (dst_samples + src_samples);
                        assert(bpe_total);

                        typedef struct {
                           unsigned num_all_images;
                           api_image *src;
                           api_image *dst;
                           api_image *dst_color[MAX_COLOR_ATTACHMENTS];
                           api_image *dst_zs;
                           api_image *all[MAX_COLOR_ATTACHMENTS + 1];
                           api_framebuffer *src_fb;
                           api_framebuffer *dst_fb;
                        } ring_element_struct;

                        /* Create textures. */
                        struct {
                           unsigned dst_width;
                           unsigned dst_height;
                           unsigned dst_depth;
                           unsigned src_width;
                           unsigned src_height;
                           unsigned src_depth;
                           unsigned size;
                           bool exceeds_limits;
                           unsigned ring_size;

                           ring_element_struct *ring;
                        } sets[MAX_FB_SETS] = {0};

                        api_image **allocated_srcs = calloc(MAX_RING_SIZE, sizeof(allocated_srcs[0]));
                        unsigned num_allocated_srcs = 0;
                        unsigned num_image_sets = 0;

                        for (uint64_t size = MIN_SIZE; size <= max_size; size <<= SIZE_LSHIFT_STEP) {
                           unsigned eff_size = size >> (DEBUG_DUMP_IMAGES ? 4 : 0);
                           unsigned num_pixels = eff_size / bpe_total;
                           unsigned width = 1, height = 1, depth = 1;

                           if (is_scaled_blit(test_index))
                              num_pixels = eff_size / (3 * bpe);

                           assert(num_image_sets < ARRAY_SIZE(sets));

                           /* Determine the size. The total memory footprint of all images must be as close
                            * as possible to "eff_size".
                            */
                           if (img_type == VK_IMAGE_TYPE_2D) {
                              unsigned num_pixels_per_layer = num_pixels / layers;

                              width = height = get_next_power_of_two(ceil(sqrt(num_pixels_per_layer)));

                              if (IS_POT(bpe_total) && IS_POT(num_pixels_per_layer)) {
                                 while (width * height != num_pixels_per_layer) {
                                    if (width > height)
                                       width /= 2;
                                    else
                                       height /= 2;
                                 }
                              } else {
                                 width = height = sqrt(num_pixels_per_layer);
                              }

                              depth = layers;
                           } else if (img_type == VK_IMAGE_TYPE_3D) {
                              assert(!multiple_attachments);

                              width = height = depth = get_next_power_of_two(pow(size / bpe_total, 0.333334));

                              for (unsigned i = 0; width * height * depth != num_pixels; i++) {
                                 if (i % 3 == 2)
                                    width /= 2;
                                 else if (i % 3 == 1)
                                    height /= 2;
                                 else
                                    depth /= 2;
                              }
                           } else {
                              error("invalid image type in imgbw allocation");
                           }

                           sets[num_image_sets].size = size;

                           sets[num_image_sets].src_width = width;
                           sets[num_image_sets].src_height = height;
                           sets[num_image_sets].src_depth = depth;

                           sets[num_image_sets].dst_width = width;
                           sets[num_image_sets].dst_height = height;
                           sets[num_image_sets].dst_depth = depth;

                           if (test_index == TEST_BLIT_MINIFY_NEAREST ||
                               test_index == TEST_BLIT_MINIFY_LINEAR) {
                              sets[num_image_sets].src_width *= SQRT_2;
                              sets[num_image_sets].src_height *= SQRT_2;
                           } else if (test_index == TEST_BLIT_MAGNIFY_NEAREST ||
                                      test_index == TEST_BLIT_MAGNIFY_LINEAR) {
                              sets[num_image_sets].dst_width *= SQRT_2;
                              sets[num_image_sets].dst_height *= SQRT_2;
                           }

                           sets[num_image_sets].exceeds_limits = false;

                           /* Cache misses are implemented by cycling through a ring of images
                            * throughout testing instead of running the test on a single image
                            * to ensure that no image can stay in caches between tests assuming
                            * the cache isn't enormous. HW fast clear and compression might be
                            * able to defeat this in some cases.
                            */
                           sets[num_image_sets].ring_size = cache_miss ? max_size / size : 1;
                           assert(sets[num_image_sets].ring_size);

                           if (sets[num_image_sets].ring_size > 1) {
                              const unsigned num_images =
                                 !is_clear(test_index) + formats[format_index].num_color_attachments +
                                 !!formats[format_index].zs_format;

                              /* Don't allow the tested size to use >= 25% of max_memory_allocations because
                               * the ring can be very large.
                               */
                              sets[num_image_sets].exceeds_limits |=
                                 sets[num_image_sets].ring_size * num_images >= ctx->max_memory_allocations / 4;

                              /* Skip formats that may exhaust memory with cache miss tests due to
                               * GPU-specific per-layer padding.
                               */
                              sets[num_image_sets].exceeds_limits |=
                                 (samples > 1 || formats[format_index].zs_format) && size < 4 * layers * MIN_SIZE;
                           }

                           /* Check against limits. */
                           if (img_type == VK_IMAGE_TYPE_2D) {
                              sets[num_image_sets].exceeds_limits |=
                                 sets[num_image_sets].dst_width > ctx->max_image_dim_2d ||
                                 sets[num_image_sets].dst_height > ctx->max_image_dim_2d ||
                                 sets[num_image_sets].dst_depth > ctx->max_image_layers ||
                                 sets[num_image_sets].src_width > ctx->max_image_dim_2d ||
                                 sets[num_image_sets].src_height > ctx->max_image_dim_2d ||
                                 sets[num_image_sets].src_depth > ctx->max_image_layers;
                           } else if (img_type == VK_IMAGE_TYPE_3D) {
                              sets[num_image_sets].exceeds_limits |=
                                 sets[num_image_sets].dst_width > ctx->max_image_dim_3d ||
                                 sets[num_image_sets].dst_height > ctx->max_image_dim_3d ||
                                 sets[num_image_sets].dst_depth > ctx->max_image_dim_3d ||
                                 sets[num_image_sets].src_width > ctx->max_image_dim_3d ||
                                 sets[num_image_sets].src_height > ctx->max_image_dim_3d ||
                                 sets[num_image_sets].src_depth > ctx->max_image_dim_3d;
                           } else {
                              error("invalid image type in imgbw allocation");
                           }

                           if (stage == RUN && !unsupported && !sets[num_image_sets].exceeds_limits) {
                              sets[num_image_sets].ring = calloc(sets[num_image_sets].ring_size,
                                                                 sizeof(ring_element_struct));

                              VkImageUsageFlags dst_usage =
                                 (test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_READ ?
                                     VK_IMAGE_USAGE_SAMPLED_BIT : 0) |
                                 (test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL ?
                                     VK_IMAGE_USAGE_STORAGE_BIT : 0);

                              for (unsigned r = 0; r < sets[num_image_sets].ring_size; r++) {
                                 if (!is_clear(test_index)) {
                                    assert(!multiple_attachments);

                                    sets[num_image_sets].ring[r].src =
                                       ctx->create_image(ctx, img_type,
                                                         formats[format_index].color_format ?
                                                            formats[format_index].color_format :
                                                            formats[format_index].zs_format,
                                                         sets[num_image_sets].src_width,
                                                         sets[num_image_sets].src_height,
                                                         sets[num_image_sets].src_depth, src_samples, src_tiling,
                                                         api_heap_device,
                                                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                                         VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                                         (formats[format_index].color_format ?
                                                             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT :
                                                             VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT),
                                                         VK_IMAGE_LAYOUT_UNDEFINED);
                                    assert(sets[num_image_sets].ring[r].src);

                                    sets[num_image_sets].ring[r].all[sets[num_image_sets].ring[r].num_all_images++] =
                                       sets[num_image_sets].ring[r].src;
                                    allocated_srcs[num_allocated_srcs++] = sets[num_image_sets].ring[r].src;

                                    sets[num_image_sets].ring[r].src_fb =
                                       ctx->create_framebuffer(ctx, formats[format_index].num_color_attachments,
                                                               formats[format_index].color_format ?
                                                                  &sets[num_image_sets].ring[r].src : NULL,
                                                               formats[format_index].zs_format ?
                                                                  sets[num_image_sets].ring[r].src : NULL,
                                                               sets[num_image_sets].src_width,
                                                               sets[num_image_sets].src_height,
                                                               src_samples, 0x1);
                                 }

                                 for (unsigned i = 0; i < formats[format_index].num_color_attachments; i++) {
                                    sets[num_image_sets].ring[r].dst_color[i] =
                                       ctx->create_image(ctx, img_type, formats[format_index].color_format,
                                                         sets[num_image_sets].dst_width,
                                                         sets[num_image_sets].dst_height,
                                                         sets[num_image_sets].dst_depth, dst_samples, dst_tiling,
                                                         api_heap_device,
                                                         VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | dst_usage,
                                                         VK_IMAGE_LAYOUT_UNDEFINED);

                                    sets[num_image_sets].ring[r].all[sets[num_image_sets].ring[r].num_all_images++] =
                                       sets[num_image_sets].ring[r].dst_color[i];
                                 }

                                 if (formats[format_index].zs_format) {
                                    sets[num_image_sets].ring[r].dst_zs =
                                       ctx->create_image(ctx, img_type, formats[format_index].zs_format,
                                                         sets[num_image_sets].dst_width,
                                                         sets[num_image_sets].dst_height,
                                                         sets[num_image_sets].dst_depth, dst_samples, dst_tiling,
                                                         api_heap_device,
                                                         VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | dst_usage,
                                                         VK_IMAGE_LAYOUT_UNDEFINED);

                                    sets[num_image_sets].ring[r].all[sets[num_image_sets].ring[r].num_all_images++] =
                                       sets[num_image_sets].ring[r].dst_zs;
                                 }

                                 if (!multiple_attachments) {
                                    sets[num_image_sets].ring[r].dst = sets[num_image_sets].ring[r].dst_color[0] ?
                                                                  sets[num_image_sets].ring[r].dst_color[0] :
                                                                  sets[num_image_sets].ring[r].dst_zs;
                                    assert(sets[num_image_sets].ring[r].dst);
                                 }

                                 sets[num_image_sets].ring[r].dst_fb =
                                    ctx->create_framebuffer(ctx, formats[format_index].num_color_attachments,
                                                            sets[num_image_sets].ring[r].dst_color,
                                                            sets[num_image_sets].ring[r].dst_zs,
                                                            sets[num_image_sets].dst_width,
                                                            sets[num_image_sets].dst_height,
                                                            dst_samples, 0x1);
                              }
                           }

                           num_image_sets++;
                        }

                        for (unsigned fill_option = 0; fill_option < NUM_FILLS; fill_option++) {
                           bool match = false;

                           for (unsigned region_option = 0; region_option < NUM_REGIONS; region_option++) {
                              if (should_test_fill_and_region(ctx, test_index, img_type, format_index,
                                                              samples, src_samples, cache_miss,
                                                              layers, layout, fill_option,
                                                              region_option)) {
                                 match = true;
                                 break;
                              }
                           }

                           if (!match)
                              continue;

                           api_clear_values clear_values = {0};

                           if (formats[format_index].color_format) {
                              clear_values.color =
                                 format_is_integer(formats[format_index].color_format) ?
                                    (fill_option == FILL_BLACK ? black_color_uint : solid_color_uint) :
                                    (fill_option == FILL_BLACK ? black_color_float : solid_color_float);
                           }

                           if (formats[format_index].zs_format) {
                              clear_values.zs.depth = fill_option == FILL_BLACK ? 0 : 0.4;
                              clear_values.zs.stencil = fill_option == FILL_BLACK ? 0 : 0x55;
                           }

                           /* Fill the source texture. */
                           if (stage == RUN && !unsupported && !is_clear(test_index)) {
                              ctx->begin_cmdbuf(ctx, api_queue_gfx);

                              for (unsigned set = 0; set < num_image_sets; set++) {
                                 if (sets[set].exceeds_limits)
                                    continue;

                                 for (unsigned r = 0; r < sets[set].ring_size; r++) {
                                    if (fill_option >= FILL_GRADIENT &&
                                        fill_option <= FILL_RANDOM) {
                                       ctx->begin_render_pass(ctx, &(api_render_pass_desc){
                                                                 .fb = sets[set].ring[r].src_fb,
                                                                 .clear = fill_option >= FILL_SMOOTH_64X64_TRIANGLES,
                                                              });
                                    }

                                    switch (fill_option) {
                                    case FILL_BLACK:
                                    case FILL_SOLID: {
                                       ctx->clear_image(ctx, sets[set].ring[r].src, NULL, &clear_values);
                                       break;
                                    }

                                    case FILL_GRADIENT:
                                       set_gradient_pixels(ctx, misc_state, sets[set].ring[r].src,
                                                           sets[set].ring[r].src_fb, set);
                                       break;

                                    case FILL_RANDOM:
                                       set_random_pixels(ctx, misc_state, sets[set].ring[r].src,
                                                         sets[set].ring[r].src_fb, set);
                                       break;

                                    case FILL_SMOOTH_64X64_TRIANGLES:
                                    case FILL_SMOOTH_32X32_TRIANGLES:
                                    case FILL_SMOOTH_16X16_TRIANGLES:
                                    case FILL_SMOOTH_8X8_TRIANGLES:
                                    case FILL_SMOOTH_4X4_TRIANGLES:
                                    case FILL_TEXTURED_32X32_TRIANGLES:
                                    case FILL_TEXTURED_16X16_TRIANGLES:
                                    case FILL_TEXTURED_8X8_TRIANGLES:
                                    case FILL_TEXTURED_4X4_TRIANGLES:
                                       draw_triangles(ctx, misc_state,
                                                      fill_option >= FILL_TEXTURED_32X32_TRIANGLES,
                                                      fill_option >= FILL_TEXTURED_32X32_TRIANGLES ?
                                                         fill_option - FILL_TEXTURED_32X32_TRIANGLES + 1 :
                                                         fill_option - FILL_SMOOTH_64X64_TRIANGLES,
                                                      sets[set].ring[r].src_fb, set, format_index);
                                       break;

                                    default:
                                       error("invalid fill option");
                                    }

                                    if (fill_option >= FILL_GRADIENT &&
                                        fill_option <= FILL_RANDOM)
                                       ctx->end_render_pass(ctx);
                                 }
                              }

                              ctx->barrier_images(ctx, num_allocated_srcs, allocated_srcs, false,
                                                  api_queue_gfx, api_queue_gfx, 0);
                              ctx->end_cmdbuf_and_submit(ctx, api_wait_all_queues, NULL, NULL);

                              if (DEBUG_DUMP_IMAGES) {
                                 for (unsigned set = 0; set < num_image_sets; set++) {
                                    if (sets[set].exceeds_limits)
                                       continue;

                                    verify_content(ctx, sets[set].ring[0].src, test_index, format_index, layout,
                                                   fill_option);
                                 }
                              }
                           }

                           if (stage == RUN && !unsupported && test_index == TEST_COPY &&
                               ctx->options.queue != api_queue_gfx) {
                              transfer_ownership(ctx, num_allocated_srcs, allocated_srcs, api_queue_gfx,
                                                 ctx->options.queue);
                           }

                           for (unsigned region_option = 0; region_option < NUM_REGIONS; region_option++) {
                              if (!should_test_fill_and_region(ctx, test_index, img_type, format_index,
                                                               samples, src_samples, cache_miss,
                                                               layers, layout, fill_option,
                                                               region_option))
                                 continue;

                              if (stage == REPORT) {
                                 print_table_row(ctx, max_size, false, test_index, img_type, format_index, samples,
                                                 layers, cache_miss, layout, fill_option, region_option);
                              }

                              bool report_na = unsupported;

                              if (test_index == TEST_RESOLVE && region_option == REGION_FULL_YFLIP &&
                                  !ctx->has_resolve_image_yflip)
                                 report_na = true;

                              if (test_index == TEST_CLEAR_IMAGE && region_option != REGION_FULL &&
                                  !ctx->has_clear_image_region)
                                 report_na = true;

                              for (unsigned set = 0; set < num_image_sets; set++) {
                                 if (stage == INIT_AND_COUNT_TESTS)
                                    (*num_tests)++;

                                 if (report_na || sets[set].exceeds_limits ||
                                     /* Skip partial regions that would be too small. */
                                     (region_option == REGION_PARTIAL &&
                                      sets[set].dst_width <= 16 && sets[set].dst_height <= 16)) {
                                    if (stage == RUN)
                                       print_progress(*num_tests, &num_visited_tests, 50);

                                    if (stage == REPORT)
                                       fprintf(ctx->output, ",%10s", "n/a");

                                    continue;
                                 }

                                 api_image_box src_box = {0}, dst_box = {0};

                                 /* Determine the box. */
                                 dst_box.width = sets[set].dst_width;
                                 dst_box.height = sets[set].dst_height;
                                 dst_box.depth = sets[set].dst_depth;

                                 src_box.width = sets[set].src_width;
                                 src_box.height = sets[set].src_height;
                                 src_box.depth = sets[set].src_depth;

                                 switch (region_option) {
                                 case REGION_FULL:
                                    break;

                                 case REGION_FULL_YFLIP:
                                    src_box.y = src_box.height;
                                    src_box.height = -src_box.height;
                                    break;

                                 case REGION_PARTIAL: {
                                    assert(!is_scaled_blit(test_index));
                                    assert(dst_box.width >= 2);
                                    assert(dst_box.height >= 2);

                                    const unsigned off = 3;

                                    dst_box.x = off;
                                    dst_box.width -= off;

                                    if (img_type >= VK_IMAGE_TYPE_2D) {
                                       dst_box.y = off;
                                       dst_box.height -= off;
                                    }

                                    src_box = dst_box;
                                    break;
                                 }

                                 default:
                                    error("invalid box option");
                                 }

                                 assert(dst_box.x >= 0);
                                 assert(dst_box.y >= 0);
                                 assert(dst_box.z >= 0);
                                 assert(dst_box.width > 0);
                                 assert(dst_box.height > 0);
                                 assert(dst_box.depth > 0);
                                 assert(dst_box.x + dst_box.width <= sets[set].dst_width);
                                 assert(dst_box.y + dst_box.height <= sets[set].dst_height);
                                 assert(dst_box.z + dst_box.depth <= sets[set].dst_depth);

                                 if (!is_clear(test_index)) {
                                    assert(src_box.width);
                                    assert(src_box.height);
                                    assert(src_box.depth > 0);
                                    if (src_box.width > 0) {
                                       assert(src_box.x >= 0);
                                       assert(src_box.x + src_box.width <= sets[set].src_width);
                                    } else {
                                       assert(src_box.x + src_box.width >= 0);
                                       assert(src_box.x - 1 < sets[set].src_width);
                                    }
                                    if (src_box.height > 0) {
                                       assert(src_box.y >= 0);
                                       assert(src_box.y + src_box.height <= sets[set].src_height);
                                    } else {
                                       assert(src_box.y + src_box.height >= 0);
                                       assert(src_box.y - 1 < sets[set].src_height);
                                    }
                                    assert(src_box.z >= 0);
                                    assert(src_box.z + src_box.depth <= sets[set].src_depth);
                                 }

                                 const unsigned num_runs =
                                    MAX2(MIN2(ctx->options.exec_size / sets[set].size, MAX_RUNS), 1);

                                 /* For cache misses, warm up is only meant to initialize destinations
                                  * to deterministic content and HW compression level and transition
                                  * images from UNDEFINED layouts for result stability.
                                  */
                                 const unsigned num_warmup_runs =
                                    cache_miss ? sets[set].ring_size :
                                                 MAX2(HIT_WARMUP_SIZE / sets[set].size, 1);

                                 if (stage == RUN) {
                                    unsigned ring_elem = 0;

                                    ctx->begin_cmdbuf(ctx, ctx->options.queue);

                                    /* Run tests. */
                                    for (unsigned i = 0; i < num_warmup_runs + num_runs; i++) {
                                       /* The first few just warm up caches and the hw. */
                                       if (i == num_warmup_runs) {
                                          ctx->driver_workaround(ctx, WA_RDNA4_TIMESTAMP_BUG);
                                          ctx->write_next_query_value(ctx, timestamps);
                                       }

                                       switch (test_index) {
                                       case TEST_CLEAR_ATTACHMENTS_THEN_DRAW_SOLID:
                                       case TEST_CLEAR_FB_THEN_DRAW_SOLID:
                                       case TEST_CLEAR_FB_THEN_DRAW_TEXTURED:
                                       case TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_READ:
                                       case TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL:
                                          ctx->begin_render_pass(ctx,
                                                                 &(api_render_pass_desc) {
                                                                    .fb = sets[set].ring[ring_elem].dst_fb,
                                                                    .clear = test_index != TEST_CLEAR_ATTACHMENTS_THEN_DRAW_SOLID,
                                                                    .clear_values = clear_values,
                                                                 });

                                          if (test_index == TEST_CLEAR_ATTACHMENTS_THEN_DRAW_SOLID) {
                                             ctx->clear_attachments(ctx,
                                                                    &(api_clear_attachments_desc){
                                                                       .box = dst_box,
                                                                       .clear_values = clear_values,
                                                                    });
                                          }

                                          draw_solid_or_textured(ctx, misc_state,
                                                                 sets[set].ring[ring_elem].dst_fb,
                                                                 set, format_index,
                                                                 test_index == TEST_CLEAR_FB_THEN_DRAW_TEXTURED);

                                          ctx->end_render_pass(ctx);
                                          ctx->barrier_images(ctx, sets[set].ring[ring_elem].num_all_images,
                                                              sets[set].ring[ring_elem].all, false, ctx->options.queue,
                                                              ctx->options.queue,
                                                              test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_READ ?
                                                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL :
                                                                 test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL ?
                                                                    VK_IMAGE_LAYOUT_GENERAL : 0);
                                          break;

                                       case TEST_CLEAR_IMAGE:
                                          assert(region_option != REGION_FULL_YFLIP);
                                          ctx->clear_image(ctx, sets[set].ring[ring_elem].dst,
                                                           region_option == REGION_FULL ? NULL : &dst_box,
                                                           &clear_values);
                                          ctx->barrier_images(ctx, sets[set].ring[ring_elem].num_all_images,
                                                              sets[set].ring[ring_elem].all, false, ctx->options.queue,
                                                              ctx->options.queue, 0);
                                          break;

                                       case TEST_COPY:
                                       case TEST_BLIT:
                                       case TEST_BLIT_MINIFY_NEAREST:
                                       case TEST_BLIT_MINIFY_LINEAR:
                                       case TEST_BLIT_MAGNIFY_NEAREST:
                                       case TEST_BLIT_MAGNIFY_LINEAR:
                                       case TEST_RESOLVE: {
                                          ctx->blit_image(ctx,
                                                          &(api_blit_desc){
                                                             .dst = sets[set].ring[ring_elem].dst,
                                                             .dst_box = dst_box,
                                                             .src = sets[set].ring[ring_elem].src,
                                                             .src_box = src_box,
                                                             .is_copy = test_index == TEST_COPY,
                                                             .linear_filter =
                                                               test_index == TEST_BLIT_MINIFY_LINEAR ||
                                                               test_index == TEST_BLIT_MAGNIFY_LINEAR,
                                                          });
                                          ctx->barrier_images(ctx, sets[set].ring[ring_elem].num_all_images,
                                                              sets[set].ring[ring_elem].all, false, ctx->options.queue,
                                                              ctx->options.queue, 0);
                                          break;
                                       }

                                       default:
                                          error("invalid test type");
                                       }

                                       ring_elem = (ring_elem + 1) % sets[set].ring_size;
                                    }

                                    ctx->write_next_query_value(ctx, timestamps);
                                    ctx->end_cmdbuf_and_submit(ctx, api_wait_all_queues, NULL, NULL);
                                 }

                                 if (stage == RUN)
                                    print_progress(*num_tests, &num_visited_tests, 50);

                                 /* Get results. */
                                 if (stage == REPORT) {
                                    uint64_t num_dst_pixels = (uint64_t)num_runs * dst_box.width *
                                                              dst_box.height * dst_box.depth;
                                    uint64_t num_src_pixels = (uint64_t)num_runs * abs(src_box.width) *
                                                              abs(src_box.height) * abs(src_box.depth);
                                    uint64_t bytes = bpe * (num_dst_pixels * dst_samples +
                                                            num_src_pixels * src_samples);

                                    if (test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID ||
                                        test_index == TEST_CLEAR_FB_THEN_DRAW_TEXTURED ||
                                        test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_READ ||
                                        test_index == TEST_CLEAR_FB_THEN_DRAW_SOLID_THEN_TRANSITION_GENERAL ||
                                        test_index == TEST_CLEAR_ATTACHMENTS_THEN_DRAW_SOLID) {
                                       uint64_t drawn_dst_pixels = (uint64_t)num_runs * sets[set].dst_width *
                                                                   sets[set].dst_height * sets[set].dst_depth;

                                       bytes += drawn_dst_pixels * bpe * dst_samples;
                                    }

                                    uint64_t items = ctx->options.pix ? num_dst_pixels : bytes;

                                    print_result_from_next_timestamps(ctx, timestamps, items, "%10.2f",
                                                                      "%10.2f", NULL, "%10s", 30);
                                 }
                              }

                              if (stage == REPORT)
                                 fprintf(ctx->output, "\n");
                           }

                           if (stage == RUN && !unsupported && test_index == TEST_COPY &&
                               ctx->options.queue != api_queue_gfx) {
                              transfer_ownership(ctx, num_allocated_srcs, allocated_srcs, ctx->options.queue,
                                                 api_queue_gfx);
                           }
                        }

                        if (stage == RUN && !unsupported) {
                           ctx->wait_for_idle(ctx);

                           /* Release draw_solid/textured pipelines because they are tied to specific FB states. */
                           for (unsigned i = 0; i < ARRAY_SIZE(misc_state->pipeline_draw_after_clear); i++) {
                              for (unsigned j = 0; j < 2; j++) {
                                 if (misc_state->pipeline_draw_after_clear[i][j]) {
                                    ctx->destroy_gfx_pipeline(ctx, misc_state->pipeline_draw_after_clear[i][j]);
                                    misc_state->pipeline_draw_after_clear[i][j] = NULL;
                                 }
                              }
                           }

                           /* Release pipeline_draw_gradient_random pipelines because they are tied to specific FB states. */
                           for (unsigned i = 0; i < ARRAY_SIZE(misc_state->pipeline_draw_gradient_random); i++) {
                              for (unsigned j = 0; j < 2; j++) {
                                 if (misc_state->pipeline_draw_gradient_random[i][j]) {
                                    ctx->destroy_gfx_pipeline(ctx, misc_state->pipeline_draw_gradient_random[i][j]);
                                    misc_state->pipeline_draw_gradient_random[i][j] = NULL;
                                 }
                              }
                           }

                           /* Release draw_triangles pipelines because they are tied to specific FB states. */
                           for (unsigned i = 0; i < ARRAY_SIZE(misc_state->pipeline_draw_triangles); i++) {
                              for (unsigned j = 0; j < 2; j++) {
                                 if (misc_state->pipeline_draw_triangles[i][j]) {
                                    ctx->destroy_gfx_pipeline(ctx, misc_state->pipeline_draw_triangles[i][j]);
                                    misc_state->pipeline_draw_triangles[i][j] = NULL;
                                 }
                              }
                           }

                           for (unsigned set = 0; set < num_image_sets; set++) {
                              if (sets[set].exceeds_limits)
                                 continue;

                              for (unsigned r = 0; r < sets[set].ring_size; r++) {
                                 if (sets[set].ring[r].src_fb)
                                    ctx->destroy_framebuffer(ctx, sets[set].ring[r].src_fb);
                                 if (sets[set].ring[r].dst_fb)
                                    ctx->destroy_framebuffer(ctx, sets[set].ring[r].dst_fb);
                                 for (unsigned i = 0; i < sets[set].ring[r].num_all_images; i++)
                                    ctx->destroy_image(ctx, sets[set].ring[r].all[i]);
                              }

                              free(sets[set].ring);
                           }

                           /* Reset descriptors. */
                           memset(misc_state->reset_desc, true, sizeof(misc_state->reset_desc));
                        }

                        free(allocated_srcs);
                     }
                  }
               }
            }
         }
      }
   }

   free(misc_state);
}

void
test_imgbw(api_context *ctx)
{
   unsigned num_tests = 0;

   /* 1 GB headroom for other allocations (such as command buffers). */
   const uint64_t other_allocations = 1 * GB;
   unsigned max_size = MAX_SIZE;

   /* Limit max_size based on available device memory to prevent evictions. */
   for (; max_size >= MIN_SIZE; max_size >>= SIZE_LSHIFT_STEP) {
      if (max_size * MAX_FB_SETS_LIMITED(max_size) + other_allocations <= ctx->device_memory_size)
         break;
   }

   if (max_size < MIN_SIZE)
      error("Not enough device memory for this test. At least 2 GB is recommended.");

   /* Limit max_size to the next tested size after llc_size. */
   if (ctx->options.llc_size) {
      /* Start with 2x the LLC size to ensure that are no cache hits (not even for a subset of
       * the accessed memory) for the last size.
       */
      unsigned size = get_next_power_of_two(ctx->options.llc_size) * 2;

      while (LOG2_POT(size) % SIZE_LSHIFT_STEP)
         size *= 2;

      max_size = MIN2(max_size, size);

      if (max_size < MIN_SIZE)
         error("llc_size is too small for this test.");
   } else {
      printf("Tip: To reduce execution times, set -llc-size=N to the size of the last level cache.\n");

   }

   if (!ctx->options.exec_size) {
      ctx->options.exec_size = 256 * 1024 * 1024;
      printf("Tip: To reduce execution times, set -exec-size=N to the minimum non-noisy size of memory accessed per test.\n");
   }

   if (ctx->options.pix)
      ctx->options.report_bandwidth = false;


   run(ctx, INIT_AND_COUNT_TESTS, &num_tests, NULL, max_size);

   if (!num_tests)
      return;

   api_query_pool *timestamps = ctx->create_query_pool(ctx, api_queue_gfx, num_tests * 2, api_query_timestamp);

   printf("Executing tests ...");
   fflush(stdout);
   run(ctx, RUN, &num_tests, timestamps, max_size);
   puts("");

   ctx->get_query_results(ctx, timestamps);
   run(ctx, REPORT, NULL, timestamps, max_size);
}
