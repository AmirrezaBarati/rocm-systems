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
 * AQL packet, signal and queue layouts consumed by the CP firmware.
 *
 * kfdtest depends only on libhsakmt, so these are kept here like the PM4
 * packet formats in pm4_pkt_struct_*.h. Sources:
 *  - Packet formats: HSA Runtime Programmer's Reference / HSA System
 *    Architecture spec, as rendered in ROCr hsa-runtime/inc/hsa.h
 *  - aql_signal_t:   ROCr hsa-runtime/inc/amd_hsa_signal.h (amd_signal_t)
 *  - aql_queue_t:    ROCr hsa-runtime/inc/amd_hsa_queue.h (amd_queue_t)
 * Keep the static_asserts below in sync with those headers.
 */

#ifndef __AQL_PKT_STRUCT_H__
#define __AQL_PKT_STRUCT_H__

#include <stddef.h>
#include <stdint.h>

#define AQL_PACKET_SIZE 64

/* hsa_packet_type_t */
enum aql_packet_type {
    AQL_PACKET_TYPE_VENDOR_SPECIFIC = 0,
    AQL_PACKET_TYPE_INVALID         = 1,
    AQL_PACKET_TYPE_KERNEL_DISPATCH = 2,
    AQL_PACKET_TYPE_BARRIER_AND     = 3,
    AQL_PACKET_TYPE_AGENT_DISPATCH  = 4,
    AQL_PACKET_TYPE_BARRIER_OR      = 5,
};

/* hsa_fence_scope_t */
enum aql_fence_scope {
    AQL_FENCE_SCOPE_NONE   = 0,
    AQL_FENCE_SCOPE_AGENT  = 1,
    AQL_FENCE_SCOPE_SYSTEM = 2,
};

/* hsa_packet_header_t / hsa_packet_header_width_t: bit offsets and widths */
#define AQL_PACKET_HEADER_TYPE_SHIFT                  0
#define AQL_PACKET_HEADER_TYPE_WIDTH                  8
#define AQL_PACKET_HEADER_BARRIER_SHIFT               8
#define AQL_PACKET_HEADER_BARRIER_WIDTH               1
#define AQL_PACKET_HEADER_SCACQUIRE_FENCE_SCOPE_SHIFT 9
#define AQL_PACKET_HEADER_SCACQUIRE_FENCE_SCOPE_WIDTH 2
#define AQL_PACKET_HEADER_SCRELEASE_FENCE_SCOPE_SHIFT 11
#define AQL_PACKET_HEADER_SCRELEASE_FENCE_SCOPE_WIDTH 2

static inline uint16_t aql_packet_header(enum aql_packet_type type, bool barrier,
                                         enum aql_fence_scope acquire,
                                         enum aql_fence_scope release) {
    return (uint16_t)((type << AQL_PACKET_HEADER_TYPE_SHIFT) |
                      ((barrier ? 1 : 0) << AQL_PACKET_HEADER_BARRIER_SHIFT) |
                      (acquire << AQL_PACKET_HEADER_SCACQUIRE_FENCE_SCOPE_SHIFT) |
                      (release << AQL_PACKET_HEADER_SCRELEASE_FENCE_SCOPE_SHIFT));
}

/* hsa_kernel_dispatch_packet_setup_t */
#define AQL_KERNEL_DISPATCH_PACKET_SETUP_DIMENSIONS_SHIFT 0
#define AQL_KERNEL_DISPATCH_PACKET_SETUP_DIMENSIONS_WIDTH 2

/* hsa_kernel_dispatch_packet_t */
typedef struct aql_kernel_dispatch_packet {
    union {
        struct {
            uint16_t header;
            uint16_t setup;
        };
        uint32_t full_header;
    };
    uint16_t workgroup_size_x;
    uint16_t workgroup_size_y;
    uint16_t workgroup_size_z;
    uint16_t reserved0;
    uint32_t grid_size_x;
    uint32_t grid_size_y;
    uint32_t grid_size_z;
    uint32_t private_segment_size;
    uint32_t group_segment_size;
    uint64_t kernel_object;
    uint64_t kernarg_address;       /* void* in hsa.h */
    uint64_t reserved2;
    uint64_t completion_signal;     /* hsa_signal_t: address of an aql_signal_t, 0 = none */
} aql_kernel_dispatch_packet_t;

/* hsa_barrier_and_packet_t (barrier-OR has the same layout) */
typedef struct aql_barrier_and_packet {
    uint16_t header;
    uint16_t reserved0;
    uint32_t reserved1;
    uint64_t dep_signal[5];
    uint64_t reserved2;
    uint64_t completion_signal;
} aql_barrier_and_packet_t;

/* amd_signal_kind_t */
enum aql_signal_kind {
    AQL_SIGNAL_KIND_INVALID         = 0,
    AQL_SIGNAL_KIND_USER            = 1,
    AQL_SIGNAL_KIND_DOORBELL        = -1,
    AQL_SIGNAL_KIND_LEGACY_DOORBELL = -2,
};

/* amd_signal_t: CP atomically decrements value when the packet completes and,
 * if event_mailbox_ptr is set, writes event_id there and raises an interrupt.
 */
typedef struct __attribute__((aligned(64))) aql_signal {
    int64_t kind;
    union {
        volatile int64_t value;
        volatile uint64_t *hardware_doorbell_ptr;
    };
    uint64_t event_mailbox_ptr;
    uint32_t event_id;
    uint32_t reserved1;
    uint64_t start_ts;
    uint64_t end_ts;
    uint64_t queue_ptr;             /* amd_queue_v2_t* */
    uint32_t reserved3[2];
} aql_signal_t;

/* hsa_queue_t */
typedef struct aql_hsa_queue {
    uint32_t type;
    uint32_t features;
    uint64_t base_address;          /* void* */
    uint64_t doorbell_signal;       /* hsa_signal_t */
    uint32_t size;                  /* in packets */
    uint32_t reserved1;
    uint64_t id;
} aql_hsa_queue_t;

/* amd_queue_t (original, version 1 layout). CP derives the address of this
 * structure from the queue read pointer: rptr - offsetof(read_dispatch_id).
 */
typedef struct __attribute__((aligned(64))) aql_queue {
    aql_hsa_queue_t hsa_queue;
    uint32_t caps;
    uint32_t reserved1[3];
    volatile uint64_t write_dispatch_id;
    uint32_t group_segment_aperture_base_hi;
    uint32_t private_segment_aperture_base_hi;
    uint32_t max_cu_id;
    uint32_t max_wave_id;
    volatile uint64_t max_legacy_doorbell_dispatch_id_plus_1;
    volatile uint32_t legacy_doorbell_lock;
    uint32_t reserved2[9];
    volatile uint64_t read_dispatch_id;
    uint32_t read_dispatch_id_field_base_byte_offset;
    uint32_t compute_tmpring_size;
    uint32_t scratch_resource_descriptor[4];
    uint64_t scratch_backing_memory_location;
    uint32_t reserved3[2];
    uint32_t scratch_wave64_lane_byte_size;
    uint32_t queue_properties;
    uint32_t reserved4[2];
    uint64_t queue_inactive_signal; /* hsa_signal_t */
    uint32_t reserved5[14];
} aql_queue_t;

/* hsa_queue_type_t / hsa_queue_feature_t values used to fill aql_hsa_queue_t */
#define AQL_HSA_QUEUE_TYPE_MULTI               0
#define AQL_HSA_QUEUE_FEATURE_KERNEL_DISPATCH  1

static_assert(sizeof(aql_kernel_dispatch_packet_t) == AQL_PACKET_SIZE, "AQL packet size");
static_assert(sizeof(aql_barrier_and_packet_t) == AQL_PACKET_SIZE, "AQL packet size");
static_assert(offsetof(aql_kernel_dispatch_packet_t, kernel_object) == 32, "hsa.h");
static_assert(offsetof(aql_kernel_dispatch_packet_t, completion_signal) == 56, "hsa.h");
static_assert(sizeof(aql_signal_t) == 64, "amd_hsa_signal.h");
static_assert(offsetof(aql_signal_t, value) == 8, "amd_hsa_signal.h");
static_assert(offsetof(aql_signal_t, event_mailbox_ptr) == 16, "amd_hsa_signal.h");
static_assert(sizeof(aql_hsa_queue_t) == 40, "hsa.h");
static_assert(sizeof(aql_queue_t) == 256, "amd_hsa_queue.h");
static_assert(offsetof(aql_queue_t, write_dispatch_id) == 56, "amd_hsa_queue.h");
static_assert(offsetof(aql_queue_t, read_dispatch_id) == 128, "amd_hsa_queue.h");
static_assert(offsetof(aql_queue_t, compute_tmpring_size) == 140, "amd_hsa_queue.h");
static_assert(offsetof(aql_queue_t, queue_inactive_signal) == 192, "amd_hsa_queue.h");

#endif  // __AQL_PKT_STRUCT_H__
