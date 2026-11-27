/*
 * Copyright (C) 2026 Advanced Micro Devices, Inc. All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 *
 */

/*
 * AMDHSA kernel descriptor (code object v3+), as specified in LLVM's
 * AMDGPUUsage documentation, "Kernel Descriptor" section.
 *
 * Default descriptor values should come from LLVM itself: write the shader
 * with an .amdhsa_kernel block and let Assembler return the generated
 * descriptor. These definitions are for tests that want to inspect or
 * override fields; they do not depend on the installed LLVM version, whose
 * own header renames fields between releases.
 *
 * Only commonly used fields are listed; add more from AMDGPUUsage as needed.
 */

#ifndef __AMD_KERNEL_DESCRIPTOR_H__
#define __AMD_KERNEL_DESCRIPTOR_H__

#include <stddef.h>
#include <stdint.h>

typedef struct amd_kernel_descriptor {
    uint32_t group_segment_fixed_size;
    uint32_t private_segment_fixed_size;
    uint32_t kernarg_size;
    uint8_t  reserved0[4];
    int64_t  kernel_code_entry_byte_offset;  /* code address - descriptor address */
    uint8_t  reserved1[20];
    uint32_t compute_pgm_rsrc3;              /* GFX90A, GFX10+ */
    uint32_t compute_pgm_rsrc1;
    uint32_t compute_pgm_rsrc2;
    uint16_t kernel_code_properties;
    uint16_t kernarg_preload;
    uint8_t  reserved3[4];
} amd_kernel_descriptor_t;

static_assert(sizeof(amd_kernel_descriptor_t) == 64, "AMDGPUUsage kernel descriptor");
static_assert(offsetof(amd_kernel_descriptor_t, kernel_code_entry_byte_offset) == 16, "AMDGPUUsage");
static_assert(offsetof(amd_kernel_descriptor_t, compute_pgm_rsrc3) == 44, "AMDGPUUsage");
static_assert(offsetof(amd_kernel_descriptor_t, compute_pgm_rsrc1) == 48, "AMDGPUUsage");
static_assert(offsetof(amd_kernel_descriptor_t, compute_pgm_rsrc2) == 52, "AMDGPUUsage");
static_assert(offsetof(amd_kernel_descriptor_t, kernel_code_properties) == 56, "AMDGPUUsage");

/* Code entry must be 256-byte aligned */
#define AMD_KERNEL_CODE_ALIGN 256

/* Each field is described as <NAME>_SHIFT and <NAME>_WIDTH */
#define AMD_KD_FIELD_MASK(F)  (((1u << F##_WIDTH) - 1) << F##_SHIFT)
#define AMD_KD_GET(V, F)      (((V) & AMD_KD_FIELD_MASK(F)) >> F##_SHIFT)
#define AMD_KD_SET(V, F, X)   ((V) = (__typeof__(V))(((V) & ~AMD_KD_FIELD_MASK(F)) | \
                                     (((uint32_t)(X) << F##_SHIFT) & AMD_KD_FIELD_MASK(F))))

/* COMPUTE_PGM_RSRC1 */
#define KD_RSRC1_GRANULATED_WORKITEM_VGPR_COUNT_SHIFT   0
#define KD_RSRC1_GRANULATED_WORKITEM_VGPR_COUNT_WIDTH   6
#define KD_RSRC1_GRANULATED_WAVEFRONT_SGPR_COUNT_SHIFT  6   /* GFX6-GFX9; must be 0 on GFX10+ */
#define KD_RSRC1_GRANULATED_WAVEFRONT_SGPR_COUNT_WIDTH  4
#define KD_RSRC1_PRIORITY_SHIFT                         10
#define KD_RSRC1_PRIORITY_WIDTH                         2
#define KD_RSRC1_FLOAT_ROUND_MODE_32_SHIFT              12
#define KD_RSRC1_FLOAT_ROUND_MODE_32_WIDTH              2
#define KD_RSRC1_FLOAT_ROUND_MODE_16_64_SHIFT           14
#define KD_RSRC1_FLOAT_ROUND_MODE_16_64_WIDTH           2
#define KD_RSRC1_FLOAT_DENORM_MODE_32_SHIFT             16
#define KD_RSRC1_FLOAT_DENORM_MODE_32_WIDTH             2
#define KD_RSRC1_FLOAT_DENORM_MODE_16_64_SHIFT          18
#define KD_RSRC1_FLOAT_DENORM_MODE_16_64_WIDTH          2
#define KD_RSRC1_PRIV_SHIFT                             20  /* must be 0, CP sets it */
#define KD_RSRC1_PRIV_WIDTH                             1
#define KD_RSRC1_ENABLE_DX10_CLAMP_SHIFT                21  /* GFX6-GFX11 */
#define KD_RSRC1_ENABLE_DX10_CLAMP_WIDTH                1
#define KD_RSRC1_ENABLE_WG_RR_EN_SHIFT                  21  /* GFX12+ */
#define KD_RSRC1_ENABLE_WG_RR_EN_WIDTH                  1
#define KD_RSRC1_DEBUG_MODE_SHIFT                       22  /* must be 0, CP sets it */
#define KD_RSRC1_DEBUG_MODE_WIDTH                       1
#define KD_RSRC1_ENABLE_IEEE_MODE_SHIFT                 23  /* GFX6-GFX11 */
#define KD_RSRC1_ENABLE_IEEE_MODE_WIDTH                 1
#define KD_RSRC1_DISABLE_PERF_SHIFT                     23  /* GFX12+ */
#define KD_RSRC1_DISABLE_PERF_WIDTH                     1
#define KD_RSRC1_FP16_OVFL_SHIFT                        26  /* GFX9+ */
#define KD_RSRC1_FP16_OVFL_WIDTH                        1
#define KD_RSRC1_WGP_MODE_SHIFT                         29  /* GFX10+ */
#define KD_RSRC1_WGP_MODE_WIDTH                         1
#define KD_RSRC1_MEM_ORDERED_SHIFT                      30  /* GFX10+ */
#define KD_RSRC1_MEM_ORDERED_WIDTH                      1
#define KD_RSRC1_FWD_PROGRESS_SHIFT                     31  /* GFX10+ */
#define KD_RSRC1_FWD_PROGRESS_WIDTH                     1

/* COMPUTE_PGM_RSRC2 */
#define KD_RSRC2_ENABLE_PRIVATE_SEGMENT_SHIFT           0
#define KD_RSRC2_ENABLE_PRIVATE_SEGMENT_WIDTH           1
#define KD_RSRC2_USER_SGPR_COUNT_SHIFT                  1
#define KD_RSRC2_USER_SGPR_COUNT_WIDTH                  5   /* 6 bits on GFX125x */
#define KD_RSRC2_USER_SGPR_COUNT_GFX125_WIDTH           6
#define KD_RSRC2_ENABLE_TRAP_HANDLER_SHIFT              6   /* GFX6-GFX11; must be 0, CP sets it */
#define KD_RSRC2_ENABLE_TRAP_HANDLER_WIDTH              1
#define KD_RSRC2_ENABLE_SGPR_WORKGROUP_ID_X_SHIFT       7
#define KD_RSRC2_ENABLE_SGPR_WORKGROUP_ID_X_WIDTH       1
#define KD_RSRC2_ENABLE_SGPR_WORKGROUP_ID_Y_SHIFT       8
#define KD_RSRC2_ENABLE_SGPR_WORKGROUP_ID_Y_WIDTH       1
#define KD_RSRC2_ENABLE_SGPR_WORKGROUP_ID_Z_SHIFT       9
#define KD_RSRC2_ENABLE_SGPR_WORKGROUP_ID_Z_WIDTH       1
#define KD_RSRC2_ENABLE_SGPR_WORKGROUP_INFO_SHIFT       10
#define KD_RSRC2_ENABLE_SGPR_WORKGROUP_INFO_WIDTH       1
#define KD_RSRC2_ENABLE_VGPR_WORKITEM_ID_SHIFT          11  /* 0: X, 1: XY, 2: XYZ */
#define KD_RSRC2_ENABLE_VGPR_WORKITEM_ID_WIDTH          2
#define KD_RSRC2_ENABLE_EXCEPTION_ADDRESS_WATCH_SHIFT   13
#define KD_RSRC2_ENABLE_EXCEPTION_ADDRESS_WATCH_WIDTH   1
#define KD_RSRC2_ENABLE_EXCEPTION_MEMORY_SHIFT          14
#define KD_RSRC2_ENABLE_EXCEPTION_MEMORY_WIDTH          1
#define KD_RSRC2_GRANULATED_LDS_SIZE_SHIFT              15  /* must be 0, CP sets it */
#define KD_RSRC2_GRANULATED_LDS_SIZE_WIDTH              9
#define KD_RSRC2_ENABLE_EXCEPTION_INT_DIVIDE_BY_ZERO_SHIFT 30
#define KD_RSRC2_ENABLE_EXCEPTION_INT_DIVIDE_BY_ZERO_WIDTH 1

/* COMPUTE_PGM_RSRC3 */
#define KD_RSRC3_GFX90A_ACCUM_OFFSET_SHIFT              0
#define KD_RSRC3_GFX90A_ACCUM_OFFSET_WIDTH              6
#define KD_RSRC3_GFX90A_TG_SPLIT_SHIFT                  16
#define KD_RSRC3_GFX90A_TG_SPLIT_WIDTH                  1
#define KD_RSRC3_GFX10_GFX11_SHARED_VGPR_COUNT_SHIFT    0
#define KD_RSRC3_GFX10_GFX11_SHARED_VGPR_COUNT_WIDTH    4
#define KD_RSRC3_GFX11_INST_PREF_SIZE_SHIFT             4
#define KD_RSRC3_GFX11_INST_PREF_SIZE_WIDTH             6
#define KD_RSRC3_GFX11_TRAP_ON_START_SHIFT              10
#define KD_RSRC3_GFX11_TRAP_ON_START_WIDTH              1
#define KD_RSRC3_GFX11_TRAP_ON_END_SHIFT                11
#define KD_RSRC3_GFX11_TRAP_ON_END_WIDTH                1
#define KD_RSRC3_GFX12_INST_PREF_SIZE_SHIFT             4
#define KD_RSRC3_GFX12_INST_PREF_SIZE_WIDTH             8
#define KD_RSRC3_GFX12_GLG_EN_SHIFT                     13
#define KD_RSRC3_GFX12_GLG_EN_WIDTH                     1

/* kernel_code_properties: which user SGPRs CP initializes, in this order */
#define KD_PROP_ENABLE_SGPR_PRIVATE_SEGMENT_BUFFER_SHIFT 0
#define KD_PROP_ENABLE_SGPR_PRIVATE_SEGMENT_BUFFER_WIDTH 1
#define KD_PROP_ENABLE_SGPR_DISPATCH_PTR_SHIFT          1
#define KD_PROP_ENABLE_SGPR_DISPATCH_PTR_WIDTH          1
#define KD_PROP_ENABLE_SGPR_QUEUE_PTR_SHIFT             2
#define KD_PROP_ENABLE_SGPR_QUEUE_PTR_WIDTH             1
#define KD_PROP_ENABLE_SGPR_KERNARG_SEGMENT_PTR_SHIFT   3
#define KD_PROP_ENABLE_SGPR_KERNARG_SEGMENT_PTR_WIDTH   1
#define KD_PROP_ENABLE_SGPR_DISPATCH_ID_SHIFT           4
#define KD_PROP_ENABLE_SGPR_DISPATCH_ID_WIDTH           1
#define KD_PROP_ENABLE_SGPR_FLAT_SCRATCH_INIT_SHIFT     5
#define KD_PROP_ENABLE_SGPR_FLAT_SCRATCH_INIT_WIDTH     1
#define KD_PROP_ENABLE_SGPR_PRIVATE_SEGMENT_SIZE_SHIFT  6
#define KD_PROP_ENABLE_SGPR_PRIVATE_SEGMENT_SIZE_WIDTH  1
#define KD_PROP_ENABLE_WAVEFRONT_SIZE32_SHIFT           10  /* GFX10+ */
#define KD_PROP_ENABLE_WAVEFRONT_SIZE32_WIDTH           1
#define KD_PROP_USES_DYNAMIC_STACK_SHIFT                11
#define KD_PROP_USES_DYNAMIC_STACK_WIDTH                1

#endif  // __AMD_KERNEL_DESCRIPTOR_H__
