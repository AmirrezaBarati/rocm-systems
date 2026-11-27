/*
 * Copyright (C) 2014-2018 Advanced Micro Devices, Inc. All Rights Reserved.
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

#ifndef __KFD_AQL_QUEUE__H__
#define __KFD_AQL_QUEUE__H__

#include "BaseQueue.hpp"
#include "aql_pkt_struct.h"

class AqlQueue : public BaseQueue {
 public:
    AqlQueue();
    virtual ~AqlQueue();

    /* With pointers == NULL the queue allocates and owns an aql_queue_t
     * (amd_queue_t) block, as ROCr does: the read/write dispatch ids live at
     * their amd_queue_t offsets (CP derives the queue address from the read
     * pointer), the hsa_queue_t fields are filled and every ring slot is
     * invalidated, ready for SubmitAqlPacket().
     * With a caller-provided pointers buffer, pointers[0]/[1] are used as the
     * read/write dispatch ids and nothing else is set up.
     */
    virtual HSAKMT_STATUS Create(unsigned int NodeId, unsigned int size = DEFAULT_QUEUE_SIZE,
                                 HSAuint64 *pointers = NULL,
                                 unsigned int queuePercentage = DEFAULT_QUEUE_PERCENTAGE);
    virtual HSAKMT_STATUS Destroy();

    /* Copy a 64-byte AQL packet into the next ring slot, publish its first
     * dword (header + setup) last with release semantics, then bump
     * write_dispatch_id and ring the doorbell with the packet index.
     * Requires a queue created with its own aql_queue_t.
     * @return The dispatch id (ring index) of the submitted packet
     */
    HSAuint64 SubmitAqlPacket(const void *packet);

    // @return Packets consumed by CP so far (read_dispatch_id)
    HSAuint64 ReadDispatchId() { return *m_Resources.Queue_read_ptr_aql; }
    // @return Packets submitted so far (write_dispatch_id)
    HSAuint64 WriteDispatchId() { return *m_Resources.Queue_write_ptr_aql; }
    // @return The queue's aql_queue_t, or NULL if pointers were caller-provided
    aql_queue_t *AmdQueue() { return m_AmdQueue; }

    // @brief Updates queue write pointer and sets the queue doorbell to the queue write pointer
    virtual void SubmitPacket();

    // @return Read pointer in dwords
    virtual unsigned int Rptr();
    // @return Write pointer in dwords
    virtual unsigned int Wptr();
    // @return Expected m_Resources.Queue_read_ptr when all packets are consumed
    virtual unsigned int RptrWhenConsumed();

 protected:
    virtual PACKETTYPE PacketTypeSupported() { return PACKETTYPE_AQL; }

    virtual _HSA_QUEUE_TYPE GetQueueType() { return HSA_QUEUE_COMPUTE_AQL; }

    virtual void SetAqlPointers(HSAuint64 *pointers);

 private:
    HsaMemoryBuffer *m_AmdQueueBuf;
    aql_queue_t *m_AmdQueue;
};

#endif  // __KFD_AQL_QUEUE__H__
