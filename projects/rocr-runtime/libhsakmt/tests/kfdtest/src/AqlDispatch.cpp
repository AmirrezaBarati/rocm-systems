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

#include "AqlDispatch.hpp"

#include <string.h>
#include <unistd.h>

#include "GoogleTestExtension.hpp"
#include "KFDBaseComponentTest.hpp"

AqlDispatch::AqlDispatch(Assembler &asmblr, unsigned int node, const char *shaderSource,
                         size_t kernargCapacity)
    : m_IsaBuf(PAGE_SIZE, node, /*zero*/true, /*local*/false, /*exec*/true,
               /*isScratch*/false, /*isReadOnly*/false, /*isUncached*/false, /*NonPaged*/true),
      m_KernargBuf(ALIGN_UP(kernargCapacity, PAGE_SIZE), node, /*zero*/true, /*local*/false),
      m_SignalBuf(PAGE_SIZE, node, /*zero*/true, /*local*/false),
      m_Packet(DefaultPacket()),
      m_Valid(false),
      m_GfxVersion(0) {
    HsaNodeProperties props = {};
    EXPECT_SUCCESS(HSAKMT_CALL(hsaKmtGetNodeProperties, g_baseTest->m_hsakmt_current_ctx, node, &props));
    m_GfxVersion = GetGfxVersion(&props);

    // Layout: descriptor at 0, code at the next 256-byte boundary
    const size_t codeOffset = AMD_KERNEL_CODE_ALIGN;
    char *isa = m_IsaBuf.As<char *>();

    EXPECT_SUCCESS(asmblr.RunAssembleBuf(shaderSource, isa + codeOffset,
                                         m_IsaBuf.Size() - codeOffset));
    EXPECT_TRUE(asmblr.HasKernelDescriptor())
        << "AQL shaders need an .amdhsa_kernel block for their default descriptor";
    if (!asmblr.HasKernelDescriptor() || asmblr.GetInstrStreamSize() == 0)
        return;

    memcpy(isa, asmblr.GetKernelDescriptor(), sizeof(amd_kernel_descriptor_t));
    Descriptor().kernel_code_entry_byte_offset = codeOffset + asmblr.GetKernelEntryOffset();

    m_Packet.group_segment_size = Descriptor().group_segment_fixed_size;
    m_Packet.private_segment_size = Descriptor().private_segment_fixed_size;
    m_Packet.kernel_object = reinterpret_cast<HSAuint64>(isa);
    m_Packet.kernarg_address = reinterpret_cast<HSAuint64>(m_KernargBuf.As<void *>());
    m_Packet.completion_signal = reinterpret_cast<HSAuint64>(&Signal());

    Signal().kind = AQL_SIGNAL_KIND_USER;
    m_Valid = true;
}

AqlDispatch::~AqlDispatch() {
}

aql_kernel_dispatch_packet_t AqlDispatch::DefaultPacket() {
    aql_kernel_dispatch_packet_t pkt;

    memset(&pkt, 0, sizeof(pkt));
    pkt.header = aql_packet_header(AQL_PACKET_TYPE_KERNEL_DISPATCH, /*barrier*/true,
                                   AQL_FENCE_SCOPE_SYSTEM, AQL_FENCE_SCOPE_SYSTEM);
    pkt.setup = 1 << AQL_KERNEL_DISPATCH_PACKET_SETUP_DIMENSIONS_SHIFT;
    pkt.workgroup_size_x = pkt.workgroup_size_y = pkt.workgroup_size_z = 1;
    pkt.grid_size_x = pkt.grid_size_y = pkt.grid_size_z = 1;
    return pkt;
}

unsigned int AqlDispatch::VgprGranule() {
    const unsigned int major = (m_GfxVersion >> 16) & 0xff;
    const unsigned int minor = (m_GfxVersion >> 8) & 0xff;
    const unsigned int step = m_GfxVersion & 0xff;
    const bool wave32 = AMD_KD_GET(Descriptor().kernel_code_properties,
                                   KD_PROP_ENABLE_WAVEFRONT_SIZE32);

    // Same granules LLVM uses for .amdhsa_next_free_vgpr
    if (major < 10)
        return (minor >= 4 || (minor == 0 && step == 0xa)) ? 8 : 4;  // gfx90a/gfx94x/gfx950: 8
    if (major == 12 && minor == 5)
        return wave32 ? 16 : 8;
    return wave32 ? 8 : 4;
}

void AqlDispatch::SetVgprCount(unsigned int vgprs) {
    const unsigned int major = (m_GfxVersion >> 16) & 0xff;
    const unsigned int minor = (m_GfxVersion >> 8) & 0xff;
    const unsigned int step = m_GfxVersion & 0xff;
    const unsigned int granule = VgprGranule();
    const unsigned int blocks = vgprs ? (vgprs + granule - 1) / granule : 1;

    EXPECT_LE(blocks - 1, AMD_KD_FIELD_MASK(KD_RSRC1_GRANULATED_WORKITEM_VGPR_COUNT) >>
                          KD_RSRC1_GRANULATED_WORKITEM_VGPR_COUNT_SHIFT) << vgprs << " VGPRs";
    AMD_KD_SET(Descriptor().compute_pgm_rsrc1, KD_RSRC1_GRANULATED_WORKITEM_VGPR_COUNT, blocks - 1);

    // No AGPRs: arch VGPRs fill the whole allocation
    if (major == 9 && (minor >= 4 || (minor == 0 && step == 0xa)))
        AMD_KD_SET(Descriptor().compute_pgm_rsrc3, KD_RSRC3_GFX90A_ACCUM_OFFSET,
                   (blocks * granule) / 4 - 1);
}

unsigned int AqlDispatch::VgprCount() {
    return (AMD_KD_GET(Descriptor().compute_pgm_rsrc1, KD_RSRC1_GRANULATED_WORKITEM_VGPR_COUNT) + 1) *
           VgprGranule();
}

void AqlDispatch::SetLdsSize(unsigned int bytes) {
    m_Packet.group_segment_size = bytes;
    Descriptor().group_segment_fixed_size = bytes;
}

void AqlDispatch::SetDim(unsigned int gridX, unsigned int gridY, unsigned int gridZ,
                         unsigned int wgX, unsigned int wgY, unsigned int wgZ) {
    m_Packet.grid_size_x = gridX;
    m_Packet.grid_size_y = gridY;
    m_Packet.grid_size_z = gridZ;
    m_Packet.workgroup_size_x = wgX;
    m_Packet.workgroup_size_y = wgY;
    m_Packet.workgroup_size_z = wgZ;

    unsigned int dims = (gridZ > 1 || wgZ > 1) ? 3 : (gridY > 1 || wgY > 1) ? 2 : 1;
    m_Packet.setup = dims << AQL_KERNEL_DISPATCH_PACKET_SETUP_DIMENSIONS_SHIFT;
}

HSAuint64 AqlDispatch::Submit(AqlQueue &queue) {
    EXPECT_TRUE(m_Valid) << "AqlDispatch was not set up";

    if (m_Packet.completion_signal == reinterpret_cast<HSAuint64>(&Signal()))
        __atomic_store_n(&Signal().value, 1, __ATOMIC_RELEASE);

    return queue.SubmitAqlPacket(&m_Packet);
}

bool AqlDispatch::Wait(unsigned int timeoutMs) {
    HSAuint64 start = GetSystemTickCountInMicroSec();

    while (__atomic_load_n(&Signal().value, __ATOMIC_ACQUIRE) != 0) {
        if (GetSystemTickCountInMicroSec() - start >= (HSAuint64)timeoutMs * 1000)
            return false;
        usleep(100);
    }
    return true;
}
