/*
 * Copyright (C) 2015-2018 Advanced Micro Devices, Inc. All Rights Reserved.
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

#include <tuple>
#include "KFDCWSRTest.hpp"
#include "Dispatch.hpp"
#include "AqlDispatch.hpp"

void KFDCWSRTest::SetUp() {
    ROUTINE_START

    KFDBaseComponentTest::SetUp();

    ROUTINE_END
}

void KFDCWSRTest::TearDown() {
    ROUTINE_START

    KFDBaseComponentTest::TearDown();

    ROUTINE_END
}

static inline uint32_t checkCWSREnabled() {
    uint32_t cwsr_enable = 0;

    fscanf_dec("/sys/module/amdgpu/parameters/cwsr_enable", &cwsr_enable);

    return cwsr_enable;
}

/**
 * KFDCWSRTest.BasicTest
 *
 * This test dispatches the PersistentIterateIsa shader, which continuously increments a vgpr for
 * (num_witems / WAVE_SIZE) waves. While this shader is running, dequeue/requeue requests
 * are sent in a loop to trigger CWSRs.
 *
 * This is a paremeterized test. See the INSTANTIATE_TEST_CASE_P below for an explanation
 * on the parameters.
 *
 * This test defines a CWSR threshold. The shader will continuously loop until inputBuf is
 * filled with the known stop value, which occurs once cwsr_thresh CWSRs have been
 * successfully triggered.
 *
 * 4 parameterized tests are defined:
 *
 * KFDCWSRTest.BasicTest/0
 * KFDCWSRTest.BasicTest/1
 * KFDCWSRTest.BasicTest/2
 * KFDCWSRTest.BasicTest/3
 *
 * 0: 1 work-item, CWSR threshold of 10
 * 1: 256 work-items (multi-wave), CWSR threshold of 50
 * 2: 512 work-items (multi-wave), CWSR threshold of 100
 * 3: 1024 work-items (multi-wave), CWSR threshold of 1000
 */

void KFDCWSRTest::BasicTest(int gpuNode) {

    const HSAuint32 m_FamilyId = GetFamilyIdFromNodeId(gpuNode);

    Assembler* m_pAsm;
    m_pAsm = GetAssemblerFromNodeId(gpuNode);
    ASSERT_NOTNULL_GPU(m_pAsm, gpuNode);

    int num_witems = std::get<0>(GetParam());
    int cwsr_thresh = std::get<1>(GetParam());
    // Increase delay on emulator by this factor.
    const int delayMult = (g_IsEmuMode ? 20 : 1);

    if ((m_FamilyId >= FAMILY_VI) && (checkCWSREnabled())) {
        HsaMemoryBuffer isaBuffer(PAGE_SIZE, gpuNode, true, false, true);
        ASSERT_SUCCESS_GPU(m_pAsm->RunAssembleBuf(PersistentIterateIsa, isaBuffer.As<char*>()), gpuNode);

        unsigned stopval = 0x1234'5678;
        unsigned outval  = 0x8765'4321;

        // 4B per work-item ==> 1 page per 1024 work-items (take ceiling)
        unsigned bufSize = PAGE_SIZE * ((num_witems / 1024) + (num_witems % 1024 != 0));

        HsaMemoryBuffer inputBuf(bufSize, gpuNode, true, false, false);
        HsaMemoryBuffer outputBuf(bufSize, gpuNode, true, false, false);
        unsigned int* input = inputBuf.As<unsigned int*>();
        unsigned int* output = outputBuf.As<unsigned int*>();
        inputBuf.Fill(0);
        outputBuf.Fill(outval);

        PM4Queue queue;
        ASSERT_SUCCESS_GPU(queue.Create(gpuNode), gpuNode);

        Dispatch dispatch(isaBuffer);
        dispatch.SetArgs(input, output);
        dispatch.SetDim(num_witems, 1, 1);
        dispatch.Submit(queue);

        Delay(5 * delayMult);

        LOG() << "Starting iteration for " << std::dec << num_witems
              << " work items(s) (targeting " << std::dec << cwsr_thresh
              << " CWSRs)" << std::endl;

        for (int num_cwsrs = 0; num_cwsrs < cwsr_thresh; num_cwsrs++) {

            // Send dequeue request
            EXPECT_SUCCESS_GPU(queue.Update(0, BaseQueue::DEFAULT_PRIORITY, false), gpuNode);

            Delay(5 * delayMult);

            // Send requeue request
            EXPECT_SUCCESS_GPU(queue.Update(100, BaseQueue::DEFAULT_PRIORITY, false), gpuNode);

            Delay(50 * delayMult);

            // Check for reg mangling
            for (int i = 0; i < num_witems; i++) {
                EXPECT_EQ_GPU(outval, output[i], gpuNode);
            }
        }

        LOG() << "Successful completion for " << std::dec << num_witems
              << " work item(s) (CWSRs triggered: " << std::dec << cwsr_thresh
              << ")" << std::endl;
        LOG() << "Signalling shader stop..." << std::endl;

        inputBuf.Fill(stopval);

        // Wait for shader to finish or timeout if shader has vm page fault
        EXPECT_EQ_GPU(0, dispatch.SyncWithStatus(180000), gpuNode);
        EXPECT_SUCCESS_GPU(queue.Destroy(), gpuNode);
    } else {
        LOG() << "Skipping test: No CWSR present for family ID 0x" << m_FamilyId << "." << std::endl;
    }

}

TEST_P(KFDCWSRTest, BasicTest) {
    TEST_START(TESTPROFILE_RUNALL);

    ASSERT_SUCCESS(KFDTestLaunch([this](int gpuNode) {
        this->BasicTest(gpuNode);
    }));

    TEST_END
}

/**
 * Instantiates various KFDCWSRTest.BasicTest parameterizations
 * Tuple Format: (num_witems, cwsr_thresh)
 *
 * num_witems:    Defines the number of work-items.
 * cwsr_thresh:   Defines the number of CWSRs to trigger.
 */
INSTANTIATE_TEST_CASE_P(
    , KFDCWSRTest,
    ::testing::Values(
            std::make_tuple(1, 10),     /* Single Wave Test,  10 CWSR Triggers */
            std::make_tuple(256, 50),   /* Multi Wave Test,   50 CWSR Triggers */
            std::make_tuple(512, 100),  /* Multi Wave Test,  100 CWSR Triggers */
            std::make_tuple(1024, 1000) /* Multi Wave Test, 1000 CWSR Triggers */
    )
);

/**
 * KFDCWSRTest.AqlBasicTest
 *
 * AQL version of BasicTest/0: one wave of AqlPersistentIterateIsa, dispatched
 * with an AQL kernel dispatch packet, is context saved and restored
 * AQL_CWSR_COUNT times by dequeueing and requeueing its queue.
 *
 * Each cycle checks that, while the queue is dequeued, CP saved wave state
 * (hsaKmtGetQueueInfo save area and control stack are non-empty) and the wave
 * makes no progress; after requeue it makes progress again with its known
 * VGPR and SGPR values intact. Then the wave is told to exit and its
 * completion signal must fire.
 */
void KFDCWSRTest::AqlBasicTest(int gpuNode) {
    const HSAuint32 familyId = GetFamilyIdFromNodeId(gpuNode);
    const int AQL_CWSR_COUNT = 10;
    const int delayMult = (g_IsEmuMode ? 20 : 1);
    const unsigned int STOP_VALUE = 0x12345678;
    const unsigned int VGPR_VALUE = 0x87654321;
    const unsigned int SGPR_VALUE = 0x5a5a1234;

    if (familyId < FAMILY_AI || !checkCWSREnabled()) {
        LOG() << "Skipping test: needs CWSR and AQL code object v3 (gfx9+)." << std::endl;
        return;
    }

    Assembler *pAsm = GetAssemblerFromNodeId(gpuNode);
    ASSERT_NOTNULL_GPU(pAsm, gpuNode);

    HsaMemoryBuffer inputBuf(PAGE_SIZE, gpuNode, /*zero*/true, /*local*/false);
    HsaMemoryBuffer outputBuf(PAGE_SIZE, gpuNode, /*zero*/true, /*local*/false);
    volatile unsigned int *input = inputBuf.As<volatile unsigned int *>();
    volatile unsigned int *output = outputBuf.As<volatile unsigned int *>();
    output[0] = VGPR_VALUE;

    AqlDispatch dispatch(*pAsm, gpuNode, AqlPersistentIterateIsa);
    ASSERT_EQ_GPU(true, dispatch.IsValid(), gpuNode);
    dispatch.Kernarg<AqlPersistentIterateArgs>() = {
        reinterpret_cast<uint64_t>(inputBuf.As<void *>()),
        reinterpret_cast<uint64_t>(outputBuf.As<void *>()),
        SGPR_VALUE, 0};

    AqlQueue queue;
    ASSERT_SUCCESS_GPU(queue.Create(gpuNode), gpuNode);
    dispatch.Submit(queue);

    // Wait for the wave to start iterating
    HSAuint64 start = GetSystemTickCountInMicroSec();
    while (output[1] == 0 && GetSystemTickCountInMicroSec() - start < 5000000ull * delayMult)
        Delay(1);
    ASSERT_NE_GPU(0, output[1], gpuNode) << "wave did not start, read_dispatch_id="
                                         << queue.ReadDispatchId();

    for (int i = 0; i < AQL_CWSR_COUNT; i++) {
        // Dequeue: CP preempts the queue and saves the wave
        ASSERT_SUCCESS_GPU(queue.Update(0, BaseQueue::DEFAULT_PRIORITY, false), gpuNode);
        Delay(5 * delayMult);

        HsaQueueInfo info = {};
        ASSERT_SUCCESS_GPU(HSAKMT_CALL(hsaKmtGetQueueInfo, m_hsakmt_current_ctx,
                                       queue.GetResource()->QueueId, &info), gpuNode);
        EXPECT_GT(info.SaveAreaSizeInBytes, 0u) << "no wave state saved, cycle " << i;
        EXPECT_GT(info.ControlStackUsedInBytes, 0u) << "no control stack, cycle " << i;

        // Saved wave must not run
        unsigned int countSaved = output[1];
        Delay(5 * delayMult);
        EXPECT_EQ_GPU(countSaved, output[1], gpuNode) << "wave ran while dequeued, cycle " << i;

        // Requeue: CP restores the wave
        ASSERT_SUCCESS_GPU(queue.Update(100, BaseQueue::DEFAULT_PRIORITY, false), gpuNode);
        Delay(50 * delayMult);

        EXPECT_NE_GPU(countSaved, output[1], gpuNode) << "wave did not resume, cycle " << i;
        EXPECT_EQ_GPU(VGPR_VALUE, output[0], gpuNode) << "VGPR corrupted, cycle " << i;
        EXPECT_EQ_GPU(SGPR_VALUE, output[2], gpuNode) << "SGPR corrupted, cycle " << i;

        if (i == 0)
            LOG() << std::dec << "Saved " << info.SaveAreaSizeInBytes << " bytes of wave state, "
                  << info.ControlStackUsedInBytes << " bytes of control stack" << std::endl;
    }

    LOG() << std::dec << AQL_CWSR_COUNT << " CWSRs done, " << output[1] << " iterations; stopping wave"
          << std::endl;
    *input = STOP_VALUE;

    EXPECT_TRUE_GPU(dispatch.Wait(), gpuNode) << "completion signal not decremented";
    EXPECT_EQ_GPU(1, queue.ReadDispatchId(), gpuNode);
    EXPECT_SUCCESS_GPU(queue.Destroy(), gpuNode);
}

TEST_F(KFDCWSRTest, AqlBasicTest) {
    TEST_START(TESTPROFILE_RUNALL);

    ASSERT_SUCCESS(KFDTestLaunch([this](int gpuNode) {
        this->AqlBasicTest(gpuNode);
    }));

    TEST_END
}

/**
 * KFDCWSRTest.InterruptRestore
 *
 * This test verifies that CP can preempt an HQD while it is restoring a dispatch.
 * Create queue 1.
 * Start a dispatch on queue 1 which runs indefinitely and fills all CU wave slots.
 * Create queue 2, triggering context save on queue 1.
 * Start a dispatch on queue 2 which runs indefinitely and fills all CU wave slots.
 * Create queue 3, triggering context save and restore on queues 1 and 2.
 * Preempt runlist. One or both queues must interrupt context restore to preempt.
 */

void KFDCWSRTest::InterruptRestore(int gpuNode) {

    const HSAuint32 m_FamilyId = GetFamilyIdFromNodeId(gpuNode);

    Assembler* m_pAsm;
    m_pAsm = GetAssemblerFromNodeId(gpuNode);
    ASSERT_NOTNULL_GPU(m_pAsm, gpuNode);

   if ((m_FamilyId >= FAMILY_VI) && (checkCWSREnabled())) {
        HsaMemoryBuffer isaBuffer(PAGE_SIZE, gpuNode, true/*zero*/, false/*local*/, true/*exec*/);

        ASSERT_SUCCESS_GPU(m_pAsm->RunAssembleBuf(InfiniteLoopIsa, isaBuffer.As<char*>()), gpuNode);

        PM4Queue queue1, queue2, queue3;

        ASSERT_SUCCESS_GPU(queue1.Create(gpuNode), gpuNode);

        Dispatch *dispatch1, *dispatch2;

        dispatch1 = new Dispatch(isaBuffer);
        dispatch2 = new Dispatch(isaBuffer);

        dispatch1->SetDim(0x10000, 1, 1);
        dispatch2->SetDim(0x10000, 1, 1);

        dispatch1->Submit(queue1);

        ASSERT_SUCCESS_GPU(queue2.Create(gpuNode), gpuNode);

        dispatch2->Submit(queue2);

        // Give waves time to launch.
        Delay(1);

        ASSERT_SUCCESS_GPU(queue3.Create(gpuNode), gpuNode);

        EXPECT_SUCCESS_GPU(queue1.Destroy(), gpuNode);
        EXPECT_SUCCESS_GPU(queue2.Destroy(), gpuNode);
        EXPECT_SUCCESS_GPU(queue3.Destroy(), gpuNode);

        delete dispatch1;
        delete dispatch2;

    } else {
        LOG() << "Skipping test: No CWSR present for family ID 0x" << m_FamilyId << "." << std::endl;
    }
}

TEST_F(KFDCWSRTest, InterruptRestore) {
    TEST_START(TESTPROFILE_RUNALL);

    ASSERT_SUCCESS(KFDTestLaunch([this](int gpuNode) {
        this->InterruptRestore(gpuNode);
    }));

    TEST_END
}
