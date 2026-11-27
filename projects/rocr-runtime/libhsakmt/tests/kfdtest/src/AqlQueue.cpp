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

#include "AqlQueue.hpp"
#include "GoogleTestExtension.hpp"
#include "KFDBaseComponentTest.hpp"

#include <string.h>


AqlQueue::AqlQueue(void) : m_AmdQueueBuf(NULL), m_AmdQueue(NULL) {
}

void AqlQueue::SetAqlPointers(HSAuint64 *pointers) {
    if (!m_AmdQueue) {
        BaseQueue::SetAqlPointers(pointers);
        return;
    }

    m_Resources.Queue_read_ptr_aql = const_cast<HSAuint64 *>(&m_AmdQueue->read_dispatch_id);
    m_Resources.Queue_write_ptr_aql = const_cast<HSAuint64 *>(&m_AmdQueue->write_dispatch_id);
}

HSAKMT_STATUS AqlQueue::Create(unsigned int NodeId, unsigned int size, HSAuint64 *pointers,
                               unsigned int queuePercentage) {
    if (m_QueueBuf != NULL)
        Destroy();

    if (pointers == NULL) {
        /* KFD wants the read/write pointers in a GPU-mapped BO; some ASICs
         * need it non-paged (see NeedNonPagedWptr)
         */
        m_AmdQueueBuf = new HsaMemoryBuffer(PAGE_SIZE, NodeId, /*zero*/true, /*local*/false,
                                            /*exec*/false, /*isScratch*/false, /*isReadOnly*/false,
                                            /*isUncached*/false,
                                            /*NonPaged*/g_baseTest->NeedNonPagedWptr(NodeId));
        m_AmdQueue = m_AmdQueueBuf->As<aql_queue_t *>();
    }

    HSAKMT_STATUS status = BaseQueue::Create(NodeId, size, pointers, queuePercentage);
    if (status != HSAKMT_STATUS_SUCCESS) {
        delete m_AmdQueueBuf;
        m_AmdQueueBuf = NULL;
        m_AmdQueue = NULL;
        return status;
    }
    if (!m_AmdQueue)
        return status;

    unsigned int slots = m_QueueBuf->Size() / AQL_PACKET_SIZE;

    m_AmdQueue->hsa_queue.type = AQL_HSA_QUEUE_TYPE_MULTI;
    m_AmdQueue->hsa_queue.features = AQL_HSA_QUEUE_FEATURE_KERNEL_DISPATCH;
    m_AmdQueue->hsa_queue.base_address = reinterpret_cast<HSAuint64>(m_QueueBuf->As<void *>());
    m_AmdQueue->hsa_queue.size = slots;
    m_AmdQueue->read_dispatch_id_field_base_byte_offset = offsetof(aql_queue_t, read_dispatch_id);

    // CP stops at a slot whose header is not a valid packet type
    aql_kernel_dispatch_packet_t *ring = m_QueueBuf->As<aql_kernel_dispatch_packet_t *>();
    for (unsigned int i = 0; i < slots; i++)
        ring[i].header = AQL_PACKET_TYPE_INVALID;

    return status;
}

HSAKMT_STATUS AqlQueue::Destroy() {
    HSAKMT_STATUS status = BaseQueue::Destroy();

    // Keep the pointers alive while the queue still exists
    if (status == HSAKMT_STATUS_SUCCESS && m_QueueBuf == NULL) {
        delete m_AmdQueueBuf;
        m_AmdQueueBuf = NULL;
        m_AmdQueue = NULL;
    }
    return status;
}

HSAuint64 AqlQueue::SubmitAqlPacket(const void *packet) {
    EXPECT_NE((void *)m_AmdQueue, (void *)NULL) << "AQL packets need a queue created without pointers";
    if (!m_AmdQueue)
        return 0;

    unsigned int slots = m_QueueBuf->Size() / AQL_PACKET_SIZE;
    HSAuint64 index = m_AmdQueue->write_dispatch_id;

    // The caller must keep the ring from overflowing
    EXPECT_LT(index - ReadDispatchId(), slots);

    char *slot = m_QueueBuf->As<char *>() + (index % slots) * AQL_PACKET_SIZE;
    const char *src = reinterpret_cast<const char *>(packet);

    // Body first, then header + setup in one release store
    memcpy(slot + 4, src + 4, AQL_PACKET_SIZE - 4);
    __atomic_store_n(reinterpret_cast<HSAuint32 *>(slot),
                     *reinterpret_cast<const HSAuint32 *>(src), __ATOMIC_RELEASE);

    __atomic_store_n(&m_AmdQueue->write_dispatch_id, index + 1, __ATOMIC_RELEASE);
    // AQL doorbells take the dispatch id of the last packet written
    __atomic_store_n(m_Resources.Queue_DoorBell_aql, index, __ATOMIC_RELEASE);

    return index;
}

AqlQueue::~AqlQueue(void) {
    // ~BaseQueue() would only run BaseQueue::Destroy()
    Destroy();
}

unsigned int AqlQueue::Wptr() {
    return *m_Resources.Queue_write_ptr;
}

unsigned int AqlQueue::Rptr() {
    return *m_Resources.Queue_read_ptr;
}

unsigned int AqlQueue::RptrWhenConsumed() {
    return Wptr();
}

void AqlQueue::SubmitPacket() {
    // m_pending Wptr is in dwords
    *m_Resources.Queue_write_ptr = m_pendingWptr;
    *(m_Resources.Queue_DoorBell) = Wptr();
}

