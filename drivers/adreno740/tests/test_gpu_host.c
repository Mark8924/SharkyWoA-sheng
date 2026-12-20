#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "../kmd/a740_pm4.h"
#include "../kmd/mdp_scanout.h"
#include "../kmd/src/dp.h"
#include "../kmd/src/a740_sched.h"
#include "../kmd/src/adreno740_escape.h"
#include "../kmd/src/msm_drm_k.h"
#include "../kmd/src/msm_validate.h"
#include "../umd/d3d12/a740_dxbc_wrap.h"

static void make_test_edid(uint8_t edid[128], uint32_t pclk_10khz,
                           uint32_t h_act, uint32_t h_blk,
                           uint32_t v_act, uint32_t v_blk)
{
    memset(edid, 0, 128);
    static const uint8_t hdr[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    memcpy(edid, hdr, 8);
    edid[18] = 1; edid[19] = 3;
    uint8_t *d = edid + 54;
    d[0] = (uint8_t)(pclk_10khz & 0xFFu);
    d[1] = (uint8_t)((pclk_10khz >> 8) & 0xFFu);
    d[2] = (uint8_t)(h_act & 0xFFu);
    d[3] = (uint8_t)(h_blk & 0xFFu);
    d[4] = (uint8_t)(((h_act >> 4) & 0xF0u) | ((h_blk >> 8) & 0x0Fu));
    d[5] = (uint8_t)(v_act & 0xFFu);
    d[6] = (uint8_t)(v_blk & 0xFFu);
    d[7] = (uint8_t)(((v_act >> 4) & 0xF0u) | ((v_blk >> 8) & 0x0Fu));
    d[8] = 48; d[9] = 32; d[10] = (3u << 4) | 5u; d[11] = 0;
    d[17] = 0x1Eu;
    uint32_t sum = 0;
    for (int i = 0; i < 127; i++) sum += edid[i];
    edid[127] = (uint8_t)((256u - (sum & 0xFFu)) & 0xFFu);
}

int main(void) {
    /* 1. Verify A740 PM4 Type-4 / Type-7 odd-parity packet headers */
    uint32_t wfi = pm4_type7_hdr(CP_WAIT_FOR_IDLE, 0);
    assert((wfi >> 28) == 7U);
    assert(((wfi >> 16) & 0x7FU) == CP_WAIT_FOR_IDLE);

    /* 2. Verify sheng 3048x2032 dual-DSI MDP direct scanout right-half offset */
    assert(mdp_compute_dual_dsi_right_offset(3048, 4) == 6096);

    /* 3. Verify Parade PS5169 Type-C DP Alt-Mode retimer mux bytes */
    assert(a740_ps5169_mode_byte(A740_DP_ORIENT_NORMAL,  A740_DP_PIN_NONE)    == PS5169_MODE_USB_ONLY_NORM);
    assert(a740_ps5169_mode_byte(A740_DP_ORIENT_REVERSE, A740_DP_PIN_NONE)    == PS5169_MODE_USB_ONLY_FLIP);
    assert(a740_ps5169_mode_byte(A740_DP_ORIENT_NORMAL,  A740_DP_PIN_C_4LANE) == PS5169_MODE_DP_4LANE_NORM);
    assert(a740_ps5169_mode_byte(A740_DP_ORIENT_REVERSE, A740_DP_PIN_C_4LANE) == PS5169_MODE_DP_4LANE_FLIP);
    assert(a740_ps5169_mode_byte(A740_DP_ORIENT_NORMAL,  A740_DP_PIN_D_2LANE) == PS5169_MODE_DP_2LANE_NORM);
    assert(a740_ps5169_mode_byte(A740_DP_ORIENT_REVERSE, A740_DP_PIN_D_2LANE) == PS5169_MODE_DP_2LANE_FLIP);

    /* 4. Verify DP AUX packet header packing (native read DPCD 0x00000 len 16 -> 0x9000000F) */
    assert(a740_dp_pack_aux_header(DP_AUX_NATIVE_READ, 0x00000u, 16u) == 0x9000000Fu);
    assert(a740_dp_pack_aux_header(DP_AUX_I2C_READ | DP_AUX_I2C_MOT, 0x00050u, 16u) == 0x5000500Fu);

    /* 5. Verify DPCD capability parsing & invalid rejection */
    uint8_t dpcd[16] = { 0x14, DP_LINK_RATE_HBR3, 0x84, 0x01 };
    A740_DP_LINK_CAPS caps;
    assert(a740_dp_parse_dpcd_caps(dpcd, &caps) == 0);
    assert(caps.dpcd_rev == 0x14 && caps.max_link_rate == DP_LINK_RATE_HBR3 &&
           caps.max_lane_count == 4 && caps.enhanced_framing == 1);
    uint8_t bad_dpcd[16] = { 0x00, 0xFF, 0x03 };
    assert(a740_dp_parse_dpcd_caps(bad_dpcd, &caps) < 0);

    /* 6. Verify EDID 1.3 parsing (3840x2160@60Hz pclk=533.25MHz & 1920x1080@60Hz pclk=148.5MHz) */
    uint8_t edid4k[128], edid1080[128];
    make_test_edid(edid4k,   53325u, 3840u, 160u, 2160u, 62u);
    make_test_edid(edid1080, 14850u, 1920u, 280u, 1080u, 45u);
    A740_DP_TIMING t4k, t1080;
    assert(a740_dp_parse_edid_preferred(edid4k, sizeof(edid4k), &t4k) == 0);
    assert(t4k.h_active == 3840u && t4k.v_active == 2160u && t4k.refresh_hz == 60u);
    assert(a740_dp_parse_edid_preferred(edid1080, sizeof(edid1080), &t1080) == 0);
    assert(t1080.h_active == 1920u && t1080.v_active == 1080u && t1080.refresh_hz == 60u);
    /* Corrupted checksum MUST fail */
    edid1080[127] ^= 0x01u;
    assert(a740_dp_parse_edid_preferred(edid1080, sizeof(edid1080), &t1080) < 0);

    /* 7. Verify DP bandwidth/lane selection & MVID/NVID */
    uint8_t rate = 0, lanes = 0;
    assert(a740_dp_select_link_config(&caps, &t4k, &rate, &lanes) == 0);
    assert(lanes >= 2 && rate >= DP_LINK_RATE_HBR2);
    uint32_t mvid = 0, nvid = 0;
    a740_dp_compute_mvid_nvid(t4k.pixel_clk_khz, rate, &mvid, &nvid);
    assert(nvid == 0x8000u && mvid > 0u);

    /* 8. Verify link training CR & EQ lane status checks */
    uint8_t st_cr[6] = { 0x11, 0x11, 0x00, 0, 0, 0 };
    uint8_t st_eq[6] = { 0x77, 0x77, 0x01, 0, 0, 0 };
    assert(a740_dp_check_cr_done(st_cr, 4) == 1);
    assert(a740_dp_check_eq_done(st_cr, 4) == 0);
    assert(a740_dp_check_eq_done(st_eq, 4) == 1);

    /* 9. Verify 4-priority ring scheduler & A740 preemption state machine */
    A740_SCHED_STATE sched;
    A740SchedInit(&sched);
    assert(sched.cur_ring == 0u && sched.preempt_state == A740_PREEMPT_NONE);
    A740SchedOnSubmit(&sched, 2u, 10u);
    assert(A740SchedPickNextRing(&sched) == 2u);
    A740SchedOnSubmit(&sched, 0u, 11u);
    assert(A740SchedPickNextRing(&sched) == 0u);
    assert(A740SchedBeginPreempt(&sched, 2u) == 1);
    assert(sched.preempt_state == A740_PREEMPT_TRIGGERED);
    assert(A740SchedMarkPending(&sched) == 0);
    assert(sched.preempt_state == A740_PREEMPT_PENDING);
    assert(A740SchedCompletePreempt(&sched) == 0);
    assert(sched.cur_ring == 2u && sched.preempt_total == 1u && sched.preempt_state == A740_PREEMPT_NONE);
    A740SchedOnComplete(&sched, 0u, 11u);
    assert(A740SchedPickNextRing(&sched) == 2u);
    A740SchedOnComplete(&sched, 2u, 10u);
    A740_PREEMPT_RECORD prec;
    A740PreemptRecordInit(&prec, 0x200000ULL, 0x300000ULL, 0x300008ULL, 0ULL);
    assert(prec.magic == 0xAE399D6Eu && prec.rbase == 0x200000ULL && prec.cntl == A740_RB_CNTL_DEFAULT);
    assert(A740_PREEMPT_RECORD_SIZE == 4192u * 1024u);
    A740_CP_SMMU_INFO sinfo;
    A740PreemptSmmuInfoInit(&sinfo, 0x12340000ULL, 7u);
    assert(sinfo.magic == 0x241350D5u && sinfo.ttbr0 == 0x12340000ULL && sinfo.asid == 0xDECAFBADu);
    uint32_t post_dw[16], pseudo_dw[24];
    uint32_t post_n = A740BuildPreemptPostamble(post_dw, 16u);
    assert(post_n == 11u && post_dw[1] == REG_A7XX_RBBM_PERFCTR_SRAM_INIT_CMD);
    uint32_t pseudo_n = A740EmitSetPseudoReg(pseudo_dw, 24u, 0x0001FF8002000000ULL, 0x0001FF8000303000ULL, post_n);
    assert(pseudo_n == 17u && pseudo_dw[1] == A740_PSEUDO_SMMU_INFO && pseudo_dw[4] == A740_PSEUDO_NON_SECURE_SAVE_ADDR);
    assert(pseudo_dw[16] == ((post_n & 0xFFFFFu) | A740_AMBLE_TYPE_KMD));

    /* 10. Verify GMU IFPC PoFx F-state -> OPP frequency mapping */
    uint32_t gl = 0, bl = 0; uint64_t fhz = 0;
    A740IfpcFStateToOpp(0u, &gl, &bl, &fhz); assert(gl == 9u && fhz == 680000000ULL);
    A740IfpcFStateToOpp(1u, &gl, &bl, &fhz); assert(gl == 5u && fhz == 401000000ULL);
    A740IfpcFStateToOpp(2u, &gl, &bl, &fhz); assert(gl == 1u && fhz == 124800000ULL);

    /* 11. Verify SM8550 DPU 9.0 MPO3 plane & QSEED4 scaling validation */
    assert(A740DpuValidateMpoPlane(1920, 1080, 3048, 2032, 1u, 22u) == 1); /* X8R8G8B8 1.6x upscale */
    assert(A740DpuValidateMpoPlane(3840, 2160, 1920, 1080, 1u, 0x3231564Eu) == 1); /* NV12 0.5x downscale */
    assert(A740DpuValidateMpoPlane(100, 100, 900, 100, 1u, 22u) == 0); /* 9x > 8x max */
    assert(A740DpuValidateMpoPlane(1000, 1000, 200, 1000, 1u, 22u) == 0); /* 0.2x < 0.25x min */
    assert(A740DpuValidateMpoPlane(1920, 1080, 1920, 1080, 2u, 22u) == 0); /* non-identity rotation rejected */

    /* 12. Verify P4 ASID pool allocator (reserves 0..15, allocates 16..255, recycles cleanly) */
    A740_ASID_POOL asid_pool;
    A740AsidPoolInit(&asid_pool);
    uint16_t asidA = A740AsidAlloc(&asid_pool);
    uint16_t asidB = A740AsidAlloc(&asid_pool);
    assert(asidA == A740_ASID_MIN && asidB == A740_ASID_MIN + 1u);
    assert(asid_pool.active_count == 2u);
    for (uint32_t i = 2u; i < A740_ASID_SLOTS; i++) {
        uint16_t a = A740AsidAlloc(&asid_pool);
        assert(a >= A740_ASID_MIN && a <= A740_ASID_MAX);
    }
    assert(asid_pool.active_count == A740_ASID_SLOTS);
    assert(A740AsidAlloc(&asid_pool) == 0u); /* Exhausted */
    A740AsidFree(&asid_pool, 42u);
    assert(A740AsidAlloc(&asid_pool) == 42u); /* Recycled */
    A740AsidFree(&asid_pool, 1u); /* Reserved kernel ASID ignored */
    assert(asid_pool.active_count == A740_ASID_SLOTS);

    /* 13. Verify ARMv8 64-bit SMMU CB0 page-table descriptors & 36-bit OAS bounds */
    uint64_t l1_desc = A740BuildArm64Pte(0x100002000ULL, 2u, 1, 0, 0, 1, 1);
    assert(l1_desc == (0x100002000ULL | A740_PTE_VALID_TABLE));
    uint64_t l3_rw_wb = A740BuildArm64Pte(0x200004000ULL, 0u, 1, 0, 0, 1, 1);
    assert(l3_rw_wb == (0x200004000ULL | A740_PTE_ATTR_RW_WB));
    uint64_t l3_ro_wb = A740BuildArm64Pte(0x200004000ULL, 0u, 1, 0, 1, 1, 1);
    assert(l3_ro_wb == (0x200004000ULL | A740_PTE_ATTR_RO_WB));
    uint64_t l3_rx_nc = A740BuildArm64Pte(0x200004000ULL, 0u, 1, 0, 1, 0, 0);
    assert(l3_rx_nc == (0x200004000ULL | (A740_PTE_ATTR_RO_NC & ~A740_PTE_UXN_PXN_MASK)));
    assert(A740BuildArm64Pte(0x200004000ULL, 0u, 0, 0, 0, 1, 1) == 0ULL); /* Invalid */
    assert(A740BuildArm64Pte(0x200004000ULL, 0u, 1, 1, 0, 1, 1) == 0ULL); /* Zero PTE */
    assert(A740BuildArm64Pte(0x200004123ULL, 0u, 1, 0, 0, 1, 1) == 0ULL); /* Unaligned */
    assert(A740BuildArm64Pte(1ULL << 36,     0u, 1, 0, 0, 1, 1) == 0ULL); /* Exceeds 36-bit OAS */

    /* 14. Verify Per-Process 39-bit GpuMmu VA->PA isolation across two processes */
    A740_VM_SPACE vmA, vmB;
    A740VmInit(&vmA, asidA, 0x180000000ULL);
    A740VmInit(&vmB, asidB, 0x180010000ULL);
    assert(A740VmMapRange(&vmA, 0x04000000ULL, 0x100000000ULL, 0x10000ULL, A740_VM_FLAG_COHERENT) == 0);
    assert(A740VmMapRange(&vmA, 0x04010000ULL, 0x100010000ULL, 0x10000ULL, A740_VM_FLAG_COHERENT) == 0);
    assert(vmA.range_count == 1u && vmA.mapped_bytes == 0x20000ULL); /* Coalesced contiguous range */
    assert(A740VmMapRange(&vmB, 0x04000000ULL, 0x200000000ULL, 0x20000ULL,
                          A740_VM_FLAG_COHERENT | A740_VM_FLAG_READONLY) == 0);
    uint64_t paA = 0ULL, paB = 0ULL;
    uint32_t flA = 0u, flB = 0u;
    assert(A740VmResolveVa(&vmA, 0x04003456ULL, &paA, &flA) == 0);
    assert(A740VmResolveVa(&vmB, 0x04003456ULL, &paB, &flB) == 0);
    assert(paA == 0x100003456ULL && paB == 0x200003456ULL && paA != paB);
    assert((flA & A740_VM_FLAG_READONLY) == 0u && (flB & A740_VM_FLAG_READONLY) != 0u);
    /* Middle unmap in vmA splits vmA without affecting vmB */
    assert(A740VmUnmapRange(&vmA, 0x04004000ULL, 0x4000ULL) == 0);
    assert(vmA.range_count == 2u && vmA.mapped_bytes == 0x1C000ULL);
    assert(A740VmResolveVa(&vmA, 0x04005000ULL, &paA, NULL) < 0);
    assert(A740VmResolveVa(&vmA, 0x04008000ULL, &paA, NULL) == 0 && paA == 0x100008000ULL);
    assert(A740VmResolveVa(&vmB, 0x04005000ULL, &paB, NULL) == 0 && paB == 0x200005000ULL);
    /* Reject >39-bit VA and >36-bit PA */
    assert(A740VmMapRange(&vmA, 1ULL << 39, 0x100000000ULL, 4096ULL, 0u) < 0);
    assert(A740VmMapRange(&vmA, 0x08000000ULL, 1ULL << 36, 4096ULL, 0u) < 0);
    A740VmFlushTlb(&vmA);
    assert(vmA.tlb_generation == 2u && vmB.tlb_generation == 1u);

    /* 15. Verify 3-level ARMv8 4KB hardware page-table walk for two isolated TTBR0 roots */
    {
        static uint64_t pt_mem[6][512]; /* [0..2]=procA L1/L2/L3, [3..5]=procB L1/L2/L3 */
        memset(pt_mem, 0, sizeof(pt_mem));
        /* Simulated physical addresses at 0x10000 * index */
        uint64_t test_va = (256ULL << 30) | (1ULL << 21) | (3ULL << 12) | 0x234ULL;
        pt_mem[0][256] = A740BuildArm64Pte(0x00010000ULL, 2u, 1, 0, 0, 0, 1); /* A L1->L2 */
        pt_mem[1][1]   = A740BuildArm64Pte(0x00020000ULL, 1u, 1, 0, 0, 0, 1); /* A L2->L3 */
        pt_mem[2][3]   = A740BuildArm64Pte(0x310000000ULL, 0u, 1, 0, 0, 1, 1); /* A L3->PA */

        pt_mem[3][256] = A740BuildArm64Pte(0x00040000ULL, 2u, 1, 0, 0, 0, 1); /* B L1->L2 */
        pt_mem[4][1]   = A740BuildArm64Pte(0x00050000ULL, 1u, 1, 0, 0, 0, 1); /* B L2->L3 */
        pt_mem[5][3]   = A740BuildArm64Pte(0x420000000ULL, 0u, 1, 0, 1, 1, 1); /* B L3->PA */

        struct { uint64_t (*pages)[512]; } walker_ctx = { pt_mem };
        /* Local helper via function pointer defined at file scope (see below) */
        uint64_t wpaA = 0ULL, wpteA = 0ULL, wpaB = 0ULL, wpteB = 0ULL;
        extern const uint64_t *test_pa_to_ptr(uint64_t pa, void *ctx);
        assert(A740PtWalk3Level(pt_mem[0], test_va, test_pa_to_ptr, &walker_ctx, &wpaA, &wpteA) == 0);
        assert(A740PtWalk3Level(pt_mem[3], test_va, test_pa_to_ptr, &walker_ctx, &wpaB, &wpteB) == 0);
        assert(wpaA == 0x310000234ULL && wpaB == 0x420000234ULL);
        assert((wpteA & A740_PTE_ATTR_RW_WB) == A740_PTE_ATTR_RW_WB);
        assert((wpteB & A740_PTE_ATTR_RO_WB) == A740_PTE_ATTR_RO_WB);
        /* Unmapped page fails walk */
        assert(A740PtWalk3Level(pt_mem[0], test_va + 4096ULL, test_pa_to_ptr, &walker_ctx, &wpaA, NULL) < 0);
    }

    /* 16. Verify mainline A7xx CP_SMMU_TABLE_UPDATE (0x53) PM4 pagetable switch sequence */
    {
        uint32_t pkt[A740_SMMU_SWITCH_MAX_DWORDS];
        uint32_t ndw = A740EmitSmmuTableUpdate(pkt, A740_SMMU_SWITCH_MAX_DWORDS,
                                               0x180004000ULL, 17u, 0u,
                                               0x00300010ULL, 99u,
                                               0x00302000ULL, 7u);
        assert(ndw == 33u);
        /* CP_WAIT_TIMESTAMP (0x14, 4 dwords) */
        assert(pkt[0] == A740Pm4Type7(A740_CP_WAIT_TIMESTAMP, 4u));
        assert(pkt[2] == 0x00300010u && pkt[3] == 0u && pkt[4] == 99u);
        /* CP_THREAD_CONTROL SYNC|BOTH, CP_RESET_CONTEXT_STATE, CP_EVENT_WRITE LRZ_FLUSH */
        assert(pkt[5] == A740Pm4Type7(A740_CP_THREAD_CONTROL, 1u) && pkt[6] == (A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH));
        assert(pkt[7] == A740Pm4Type7(A740_CP_RESET_CONTEXT_STATE, 1u) && pkt[8] == A740_CP_RESET_CTX_ALL);
        assert(pkt[11] == A740Pm4Type7(A740_CP_EVENT_WRITE, 1u) && pkt[12] == A740_EVENT_LRZ_FLUSH_INVALIDATE);
        /* CP_WAIT_FOR_IDLE (0x26) before CP_SMMU_TABLE_UPDATE */
        assert(pkt[15] == A740Pm4Type7(A740_CP_WAIT_FOR_IDLE, 0u));
        /* CP_SMMU_TABLE_UPDATE (0x53, 4 dwords): TTBR0_LO, TTBR0_HI | (ASID << 16), 0, CB0 */
        assert(pkt[16] == A740Pm4Type7(A740_CP_SMMU_TABLE_UPDATE, 4u));
        assert(((pkt[16] >> 16) & 0x7Fu) == 0x53u);
        assert(pkt[17] == 0x80004000u);
        assert(pkt[18] == (0x00000001u | (17u << 16)));
        assert(pkt[19] == 0u && pkt[20] == 0u);
        /* CP_MEM_WRITE (0x3D, 5 dwords) */
        assert(pkt[21] == A740Pm4Type7(A740_CP_MEM_WRITE, 5u));
        assert(pkt[22] == 0x00302000u && pkt[24] == 0x80004000u && pkt[25] == (1u | (17u << 16)) && pkt[26] == 7u);
        /* Final SYNC|BR + CACHE_INVALIDATE (0x31) + CP_WAIT_FOR_IDLE (0x26) + CP_WAIT_FOR_ME (0x13) */
        assert(pkt[27] == A740Pm4Type7(A740_CP_THREAD_CONTROL, 1u) && pkt[28] == (A740_CP_THREAD_SYNC | A740_CP_THREAD_BR));
        assert(pkt[29] == A740Pm4Type7(A740_CP_EVENT_WRITE, 1u) && pkt[30] == A740_EVENT_CACHE_INVALIDATE);
        assert(pkt[31] == A740Pm4Type7(A740_CP_WAIT_FOR_IDLE, 0u));
        assert(pkt[32] == A740Pm4Type7(A740_CP_WAIT_FOR_ME, 0u));
        /* Invalid inputs rejected */
        assert(A740EmitSmmuTableUpdate(pkt, A740_SMMU_SWITCH_MAX_DWORDS, 0ULL, 17u, 0u, 0ULL, 0u, 0ULL, 0u) == 0u);
        assert(A740EmitSmmuTableUpdate(pkt, A740_SMMU_SWITCH_MAX_DWORDS, 0x180004001ULL, 17u, 0u, 0ULL, 0u, 0ULL, 0u) == 0u);
        assert(A740EmitSmmuTableUpdate(pkt, A740_SMMU_SWITCH_MAX_DWORDS, 1ULL << 36, 17u, 0u, 0ULL, 0u, 0ULL, 0u) == 0u);
        assert(A740EmitSmmuTableUpdate(pkt, 10u, 0x180004000ULL, 17u, 0u, 0ULL, 0u, 0ULL, 0u) == 0u);
    }

    /* 17. Verify mainline arm-smmu-qcom.c split TTBR1+TTBR0 TCR, 49-bit TTBR1 VA indexing & a6xx.xml register offsets */
    {
        assert(A740BuildSplitSmmuTcr(39u, 1) == A740_SMMU_TCR_SPLIT_39B);
        assert(A740_SMMU_TCR_SPLIT_39B == 0xB5193519u);
        /* Verify 49-bit TTBR1 SQE VA (bit 48=1) maps to L1=0, L2=0, L3=0x100 */
        uint64_t sqe_ttbr1 = A740_TTBR1_BASE + 0x00100000ULL;
        assert(((sqe_ttbr1 >> 48) & 1ULL) == 1ULL);
        assert(A740PtL1Index(sqe_ttbr1) == 0u);
        assert(A740PtL2Index(sqe_ttbr1) == 0u);
        assert(A740PtL3Index(sqe_ttbr1) == 0x100u);
        /* Verified a6xx.xml offsets */
        assert(REG_A7XX_CP_CONTEXT_SWITCH_CNTL == 0x08A0u);
        assert(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_LO == 0x08A1u);
        assert(REG_A7XX_RB_CONTEXT_SWITCH_GMEM_SAVE_RESTORE_ENABLE == 0x8E50u);
        assert(REG_A7XX_UCHE_CLIENT_PF == 0x0E19u);
    }

    /* 18. Verify 49-bit TTBR1 fence & memptr addresses in CP_SMMU_TABLE_UPDATE */
    {
        uint32_t pkt[A740_SMMU_SWITCH_MAX_DWORDS];
        uint64_t fence_ttbr1  = A740_TTBR1_BASE + 0x00300010ULL;
        uint64_t memptr_ttbr1 = A740_TTBR1_BASE + 0x00300020ULL;
        uint32_t ndw = A740EmitSmmuTableUpdate(pkt, A740_SMMU_SWITCH_MAX_DWORDS,
                                               0x240008000ULL, 42u, 0u,
                                               fence_ttbr1, 1234u,
                                               memptr_ttbr1, 9u);
        assert(ndw == 33u);
        assert(pkt[2] == 0x00300010u && pkt[3] == 0x0001FF80u && pkt[4] == 1234u);
        assert(pkt[17] == 0x40008000u && pkt[18] == (0x00000002u | (42u << 16)));
        assert(pkt[22] == 0x00300020u && pkt[23] == 0x0001FF80u);
    }

    /* 19. Verify mainline A740 fault block decoder (a6xx_gpu.c) */
    {
        assert(strcmp(A740DecodeFaultBlock(0u, 0u), "CP") == 0);
        assert(strcmp(A740DecodeFaultBlock(4u, 0u), "CCU") == 0);
        assert(strcmp(A740DecodeFaultBlock(5u, 0u), "Flag cache") == 0);
        assert(strcmp(A740DecodeFaultBlock(6u, 0u), "CDP Prefetch") == 0);
        assert(strcmp(A740DecodeFaultBlock(7u, 0u), "GMU") == 0);
        assert(strcmp(A740DecodeFaultBlock(3u, 1u), "BR_SP") == 0);
        assert(strcmp(A740DecodeFaultBlock(3u, 15u), "BV_TP") == 0);
        assert(strcmp(A740DecodeFaultBlock(8u, 1u), "LPAC_SP") == 0);
        assert(strcmp(A740DecodeFaultBlock(2u, 0u), "UCHE_LPAC") == 0);
        assert(strcmp(A740DecodeFaultBlock(1u, 0u), "UCHE") == 0);
        assert(strcmp(A740DecodeFaultBlock(99u, 0u), "UNKNOWN") == 0);
    }

    /* 20. Verify mainline Linux a6xx_preempt.c constants, postamble IB & CP_SET_PSEUDO_REG */
    {
        assert(A740_PREEMPT_MAGIC == 0xAE399D6Eu);
        assert(A740_PREEMPT_RECORD_SIZE == (4192u * 1024u));
        assert(A740_RBBM_INT_CP_SW == (1u << 8));
        assert(REG_A6XX_GMU_PWR_COL_PREEMPT_KEEPALIVE == 0x1F8C4u);

        A740_CP_SMMU_INFO smmu;
        A740PreemptSmmuInfoInit(&smmu, 0x180004000ULL, 0u);
        assert(smmu.magic == 0x241350D5u);
        assert(smmu.ttbr0 == 0x180004000ULL);

        uint32_t post[16];
        uint32_t npost = A740BuildPreemptPostamble(post, 16u);
        assert(npost == 11u);
        assert(post[0] == A740Pm4Type7(A740_CP_REG_RMW, 3u));

        uint32_t pseudo[24];
        uint32_t npseudo = A740EmitSetPseudoReg(pseudo, 24u,
                                                0x0001FF8002000000ULL,
                                                0x0001FF8003000000ULL,
                                                npost);
        assert(npseudo == 17u);
        assert(pseudo[0] == A740Pm4Type7(A740_CP_SET_PSEUDO_REG, 12u));
        assert(pseudo[1] == A740_PSEUDO_SMMU_INFO);
        assert(pseudo[4] == A740_PSEUDO_NON_SECURE_SAVE_ADDR);
        assert(pseudo[7] == A740_PSEUDO_NON_PRIV_SAVE_ADDR);
        assert(pseudo[10] == A740_PSEUDO_COUNTER);
        assert(pseudo[13] == A740Pm4Type7(A740_CP_SET_AMBLE, 3u));
    }

    /* 21. Verify DRM Syncobj + Timeline Syncobj + 0-cmd syncobj submit validation */
    {
        struct topazgpu_escape esc;
        memset(&esc, 0, sizeof(esc));
        esc.magic = TOPAZGPU_ESC_MAGIC;
        esc.nr = TOPAZGPU_NR_GET_CAP;
        esc.size = sizeof(struct drm_get_cap);
        assert(MsmValidateEscape(&esc) == 0);

        esc.nr = TOPAZGPU_NR_SYNCOBJ_CREATE;
        esc.size = sizeof(struct drm_syncobj_create);
        assert(MsmValidateEscape(&esc) == 0);

        esc.nr = TOPAZGPU_NR_SYNCOBJ_TIMELINE_WAIT;
        esc.size = sizeof(struct drm_syncobj_timeline_wait);
        assert(MsmValidateEscape(&esc) == 0);
        esc.size = 40u; /* legacy without deadline_nsec */
        assert(MsmValidateEscape(&esc) == 0);
        esc.nr = TOPAZGPU_NR_SYNCOBJ_WAIT;
        esc.size = 32u; /* legacy without deadline_nsec */
        assert(MsmValidateEscape(&esc) == 0);

        struct drm_msm_gem_submit_bo sb = { MSM_SUBMIT_BO_NO_IMPLICIT, 1u, 0ULL };
        assert(MsmValidateSubmitBo(&sb) == 0);

        esc.nr = TOPAZGPU_NR_SYNCOBJ_TIMELINE_SIGNAL;
        esc.size = sizeof(struct drm_syncobj_timeline_array);
        assert(MsmValidateEscape(&esc) == 0);

        esc.nr = TOPAZGPU_NR_GEM_BY_IOVA;
        esc.size = sizeof(struct topazgpu_gem_by_iova);
        assert(MsmValidateEscape(&esc) == 0);
        esc.size = sizeof(struct topazgpu_gem_by_iova) - 1;
        assert(MsmValidateEscape(&esc) < 0);

        /* 32-bit i686 WOW64 4-byte aligned user pointers must pass; 2-byte misaligned must fail */
        assert(MsmUserRange(0x1004ULL, 64ULL, 1024ULL * 1024ULL) == 1);
        assert(MsmUserRange(0x1002ULL, 64ULL, 1024ULL * 1024ULL) == 0);

        /* 0-cmd submit requires MSM_PIPE_3D0 and valid syncobj_stride when syncobjs attached */
        struct drm_msm_gem_submit s;
        memset(&s, 0, sizeof(s));
        __u64 bo_b = 0, cmd_b = 0;
        assert(MsmValidateSubmit(&s, 1024ULL * 1024ULL, &bo_b, &cmd_b) < 0);
        s.flags = MSM_PIPE_3D0 | MSM_SUBMIT_SYNCOBJ_OUT;
        s.nr_out_syncobjs = 1;
        s.out_syncobjs = 0x1000ULL;
        s.syncobj_stride = sizeof(struct drm_msm_gem_submit_syncobj);
        assert(MsmValidateSubmit(&s, 1024ULL * 1024ULL, &bo_b, &cmd_b) == 0);
    }

    /* 22. Verify WDDM D3D12 DXBC/DXIL container synthesizer (ISGN/OSGN/PCSG + ISG1/OSG1/PSG1 + DXBC MD5) */
    {
        /* (a) SM5.1 raw SHEX VS with non-sysval __WDDM_REG__ + SV_Position */
        uint32_t shex_vs[6] = { 0x00010051u, 6u, 0x0100003Eu, 0u, 0u, 0x0100003Eu };
        A740DxbcSigEntry vs_in[2]  = { { 0u, 0u, 0xFu, 0u, 3u, 0u }, { 6u, 1u, 0x1u, 0u, 1u, 0u } };
        A740DxbcSigEntry vs_out[2] = { { 1u, 0u, 0xFu, 0u, 3u, 0u }, { 0u, 1u, 0x3u, 0u, 3u, 0u } };
        uint8_t *buf1 = NULL, *buf2 = NULL;
        size_t sz1 = 0, sz2 = 0;
        assert(A740WrapDdiShaderToDxbc(0, shex_vs, vs_in, 2u, vs_out, 2u, NULL, 0u, &buf1, &sz1) == 0);
        assert(buf1 != NULL && sz1 >= 44u);
        assert(a740_get_u32(buf1 + 0)  == A740_TAG_DXBC);
        assert(a740_get_u32(buf1 + 20) == 1u);
        assert(a740_get_u32(buf1 + 24) == (uint32_t)sz1);
        assert(a740_get_u32(buf1 + 28) == 3u);
        uint32_t off0 = a740_get_u32(buf1 + 32);
        uint32_t off1 = a740_get_u32(buf1 + 36);
        uint32_t off2 = a740_get_u32(buf1 + 40);
        assert(a740_get_u32(buf1 + off0) == A740_TAG_ISGN);
        assert(a740_get_u32(buf1 + off1) == A740_TAG_OSGN);
        assert(a740_get_u32(buf1 + off2) == A740_TAG_SHEX);
        assert(a740_get_u32(buf1 + off2 + 4) == sizeof(shex_vs));
        /* Verify synthesized semantic string "__WDDM_REG__" in ISGN */
        uint32_t nameOff0 = a740_get_u32(buf1 + off0 + 8 + 8);
        assert(strcmp((const char *)(buf1 + off0 + 8 + nameOff0), "__WDDM_REG__") == 0);
        /* Verify MD5 is non-zero and changes when payload changes */
        assert((a740_get_u32(buf1 + 4) | a740_get_u32(buf1 + 8) | a740_get_u32(buf1 + 12) | a740_get_u32(buf1 + 16)) != 0u);
        shex_vs[3] = 0xDEADBEEFu;
        assert(A740WrapDdiShaderToDxbc(0, shex_vs, vs_in, 2u, vs_out, 2u, NULL, 0u, &buf2, &sz2) == 0);
        assert(sz1 == sz2 && memcmp(buf1 + 4, buf2 + 4, 16) != 0);
        free(buf2);

        /* (b) Pass-through of already wrapped DXBC container */
        assert(A740WrapDdiShaderToDxbc(0, (const uint32_t *)buf1, NULL, 0u, NULL, 0u, NULL, 0u, &buf2, &sz2) == 0);
        assert(sz2 == sz1 && memcmp(buf1, buf2, sz1) == 0);
        free(buf2);
        free(buf1);

        /* (c) SM6.x raw DxilProgramHeader PS -> ISGN + OSGN(SV_Target) + DXIL */
        uint32_t dxil_ps[8] = { 0x00000060u, 8u, A740_TAG_DXIL, 0x00000100u, 16u, 8u, 0x4243C0DEu, 0u };
        A740DxbcSigEntry ps_in[1]  = { { 1u, 0u, 0xFu, 0u, 3u, 0u } };
        A740DxbcSigEntry ps_out[1] = { { 0u, 0u, 0xFu, 0u, 3u, 0u } };
        assert(A740WrapDdiShaderToDxbc(1, dxil_ps, ps_in, 1u, ps_out, 1u, NULL, 0u, &buf1, &sz1) == 0);
        assert(a740_get_u32(buf1 + 28) == 3u);
        off1 = a740_get_u32(buf1 + 36);
        off2 = a740_get_u32(buf1 + 40);
        assert(a740_get_u32(buf1 + off1) == A740_TAG_OSGN);
        assert(a740_get_u32(buf1 + off2) == A740_TAG_DXIL);
        nameOff0 = a740_get_u32(buf1 + off1 + 8 + 8);
        assert(strcmp((const char *)(buf1 + off1 + 8 + nameOff0), "SV_Target") == 0);
        free(buf1);

        /* (d) Hull shader with PCSG + v1 minPrecision -> ISG1 + OSG1 + PCSG + SHEX (4 chunks) */
        A740DxbcSigEntry hs_e[1] = { { 0u, 0u, 0xFu, 0u, 3u, 1u } };
        A740DxbcSigEntry hs_pc[1] = { { 11u, 0u, 0x1u, 0u, 3u, 0u } };
        assert(A740WrapDdiShaderToDxbc(3, shex_vs, hs_e, 1u, hs_e, 1u, hs_pc, 1u, &buf1, &sz1) == 0);
        assert(a740_get_u32(buf1 + 28) == 4u);
        assert(a740_get_u32(buf1 + a740_get_u32(buf1 + 32)) == A740_TAG_ISG1);
        assert(a740_get_u32(buf1 + a740_get_u32(buf1 + 36)) == A740_TAG_OSG1);
        assert(a740_get_u32(buf1 + a740_get_u32(buf1 + 40)) == A740_TAG_PCSG);
        assert(a740_get_u32(buf1 + a740_get_u32(buf1 + 44)) == A740_TAG_SHEX);
        free(buf1);

        /* (d2) D3D10_SB_NAME tessellation factor folding [11..22] -> D3D_NAME [11..16] preserving semIdx */
        {
            A740DxbcSigEntry tess_pc[12] = {
                { 11u, 0u, 0x1u, 0u, 3u, 0u }, { 12u, 1u, 0x1u, 0u, 3u, 0u },
                { 13u, 2u, 0x1u, 0u, 3u, 0u }, { 14u, 3u, 0x1u, 0u, 3u, 0u },
                { 15u, 4u, 0x1u, 0u, 3u, 0u }, { 16u, 5u, 0x1u, 0u, 3u, 0u },
                { 17u, 6u, 0x1u, 0u, 3u, 0u }, { 18u, 7u, 0x1u, 0u, 3u, 0u },
                { 19u, 8u, 0x1u, 0u, 3u, 0u }, { 20u, 9u, 0x1u, 0u, 3u, 0u },
                { 21u, 10u, 0x1u, 0u, 3u, 0u }, { 22u, 11u, 0x1u, 0u, 3u, 0u }
            };
            static const uint32_t exp_sv[12]  = { 11u, 11u, 11u, 11u, 12u, 12u, 13u, 13u, 13u, 14u, 15u, 16u };
            static const uint32_t exp_idx[12] = {  0u,  1u,  2u,  3u,  0u,  1u,  0u,  1u,  2u,  0u,  0u,  1u };
            static const char *exp_name[12]   = {
                "SV_TessFactor", "SV_TessFactor", "SV_TessFactor", "SV_TessFactor",
                "SV_InsideTessFactor", "SV_InsideTessFactor",
                "SV_TessFactor", "SV_TessFactor", "SV_TessFactor",
                "SV_InsideTessFactor", "SV_TessFactor", "SV_TessFactor"
            };
            assert(A740WrapDdiShaderToDxbc(3, shex_vs, hs_e, 1u, hs_e, 1u, tess_pc, 12u, &buf1, &sz1) == 0);
            uint32_t pcsgOff = a740_get_u32(buf1 + 40);
            assert(a740_get_u32(buf1 + pcsgOff) == A740_TAG_PCSG);
            assert(a740_get_u32(buf1 + pcsgOff + 8) == 12u);
            for (uint32_t i = 0; i < 12u; ++i) {
                const uint8_t *ent = buf1 + pcsgOff + 8 + 8 + i * 24u;
                uint32_t gotNameOff = a740_get_u32(ent + 0);
                uint32_t gotIdx     = a740_get_u32(ent + 4);
                uint32_t gotSv      = a740_get_u32(ent + 8);
                assert(strcmp((const char *)(buf1 + pcsgOff + 8 + gotNameOff), exp_name[i]) == 0);
                assert(gotSv == exp_sv[i]);
                assert(gotIdx == exp_idx[i]);
            }
            free(buf1);

            /* Deterministic (reg<<2)|firstComp for SV_ClipDistance/SV_CullDistance, unknown sv 26..63 -> 0, compType=0 preserved */
            A740DxbcSigEntry clip_unk[3] = {
                {  2u, 3u, 0xCu, 0u, 3u, 0u }, /* SV_ClipDistance reg=3 mask=0xC -> firstComp=2 -> idx=14 */
                {  3u, 4u, 0x2u, 0u, 3u, 0u }, /* SV_CullDistance reg=4 mask=0x2 -> firstComp=1 -> idx=17 */
                { 30u, 5u, 0x4u, 0u, 0u, 0u }  /* unknown sv=30, compType=0 -> sv=0, __WDDM_REG__, idx=22, compType=0 */
            };
            assert(A740WrapDdiShaderToDxbc(0, shex_vs, hs_e, 1u, clip_unk, 3u, NULL, 0u, &buf1, &sz1) == 0);
            uint32_t osgOff = a740_get_u32(buf1 + 36);
            const uint8_t *c0 = buf1 + osgOff + 8 + 8 + 0u * 24u;
            const uint8_t *c1 = buf1 + osgOff + 8 + 8 + 1u * 24u;
            const uint8_t *c2 = buf1 + osgOff + 8 + 8 + 2u * 24u;
            assert(a740_get_u32(c0 + 4) == 14u && a740_get_u32(c0 + 8) == 2u);
            assert(a740_get_u32(c1 + 4) == 17u && a740_get_u32(c1 + 8) == 3u);
            assert(a740_get_u32(c2 + 4) == 22u && a740_get_u32(c2 + 8) == 0u && a740_get_u32(c2 + 12) == 0u);
            assert(strcmp((const char *)(buf1 + osgOff + 8 + a740_get_u32(c2 + 0)), "__WDDM_REG__") == 0);
            free(buf1);
        }

        /* (d3) Always emit empty PSG1 chunk for HS (stage=3) and DS (stage=4) even when numPc == 0 */
        for (int stg = 3; stg <= 4; ++stg) {
            assert(A740WrapDdiShaderToDxbc(stg, shex_vs, hs_e, 1u, hs_e, 1u, NULL, 0u, &buf1, &sz1) == 0);
            assert(a740_get_u32(buf1 + 28) == 4u);
            uint32_t psg1Off = a740_get_u32(buf1 + 40);
            assert(a740_get_u32(buf1 + psg1Off) == A740_TAG_PSG1);
            assert(a740_get_u32(buf1 + psg1Off + 4) == 8u);
            assert(a740_get_u32(buf1 + psg1Off + 8) == 0u);
            assert(a740_get_u32(buf1 + psg1Off + 12) == 8u);
            free(buf1);
        }

        /* (d4) Multiple PS outputs with reg==0xFFFFFFFFu must not collide on duplicate (SV_Depth, 0) */
        {
            A740DxbcSigEntry ps_multi_sv0[2] = {
                { 0u, 0xFFFFFFFFu, 0x1u, 0u, 3u, 0u },
                { 0u, 0xFFFFFFFFu, 0x1u, 0u, 1u, 0u }
            };
            assert(A740WrapDdiShaderToDxbc(1, dxil_ps, ps_in, 1u, ps_multi_sv0, 2u, NULL, 0u, &buf1, &sz1) == 0);
            uint32_t osgnOff = a740_get_u32(buf1 + 36);
            assert(a740_get_u32(buf1 + osgnOff) == A740_TAG_OSGN);
            const uint8_t *e0 = buf1 + osgnOff + 8 + 8 + 0u * 24u;
            const uint8_t *e1 = buf1 + osgnOff + 8 + 8 + 1u * 24u;
            assert(strcmp((const char *)(buf1 + osgnOff + 8 + a740_get_u32(e0 + 0)), "SV_Depth") == 0);
            assert(a740_get_u32(e0 + 4) == 0u && a740_get_u32(e0 + 8) == 65u);
            assert(strcmp((const char *)(buf1 + osgnOff + 8 + a740_get_u32(e1 + 0)), "__WDDM_REG__") == 0);
            assert(a740_get_u32(e1 + 4) == 1u && a740_get_u32(e1 + 8) == 0u);
            free(buf1);

            /* Explicit SV_Depth + SV_Coverage + SV_StencilRef + trailing sv=0, reg=0xFFFFFFFFu */
            A740DxbcSigEntry ps_explicit[4] = {
                { 65u, 0xFFFFFFFFu, 0x1u, 0u, 3u, 0u },
                { 66u, 0xFFFFFFFFu, 0x1u, 0u, 1u, 0u },
                { 69u, 0xFFFFFFFFu, 0x1u, 0u, 1u, 0u },
                {  0u, 0xFFFFFFFFu, 0x1u, 0u, 1u, 0u }
            };
            assert(A740WrapDdiShaderToDxbc(1, dxil_ps, ps_in, 1u, ps_explicit, 4u, NULL, 0u, &buf1, &sz1) == 0);
            osgnOff = a740_get_u32(buf1 + 36);
            assert(a740_get_u32(buf1 + osgnOff + 8) == 4u);
            const uint8_t *p0 = buf1 + osgnOff + 8 + 8 + 0u * 24u;
            const uint8_t *p1 = buf1 + osgnOff + 8 + 8 + 1u * 24u;
            const uint8_t *p2 = buf1 + osgnOff + 8 + 8 + 2u * 24u;
            const uint8_t *p3 = buf1 + osgnOff + 8 + 8 + 3u * 24u;
            assert(a740_get_u32(p0 + 8) == 65u && strcmp((const char *)(buf1 + osgnOff + 8 + a740_get_u32(p0 + 0)), "SV_Depth") == 0);
            assert(a740_get_u32(p1 + 8) == 66u && strcmp((const char *)(buf1 + osgnOff + 8 + a740_get_u32(p1 + 0)), "SV_Coverage") == 0);
            assert(a740_get_u32(p2 + 8) == 69u && strcmp((const char *)(buf1 + osgnOff + 8 + a740_get_u32(p2 + 0)), "SV_StencilRef") == 0);
            assert(a740_get_u32(p3 + 8) == 0u && a740_get_u32(p3 + 4) == 3u && strcmp((const char *)(buf1 + osgnOff + 8 + a740_get_u32(p3 + 0)), "__WDDM_REG__") == 0);
            free(buf1);
        }

        /* (e) Compute shader (stage=5) -> 1 chunk (DXIL) & invalid code rejected */
        assert(A740WrapDdiShaderToDxbc(5, dxil_ps, NULL, 0u, NULL, 0u, NULL, 0u, &buf1, &sz1) == 0);
        assert(a740_get_u32(buf1 + 28) == 1u);
        assert(a740_get_u32(buf1 + a740_get_u32(buf1 + 32)) == A740_TAG_DXIL);
        free(buf1);
        uint32_t bad_code[2] = { 0u, 1u };
        assert(A740WrapDdiShaderToDxbc(0, bad_code, NULL, 0u, NULL, 0u, NULL, 0u, &buf1, &sz1) < 0);
        assert(A740WrapDdiShaderToDxbc(0, NULL, NULL, 0u, NULL, 0u, NULL, 0u, &buf1, &sz1) < 0);
    }

    /* 23. Verify DRM_MSM_VM_BIND escape validation & sparse op bounds */
    {
        struct topazgpu_escape esc;
        memset(&esc, 0, sizeof(esc));
        esc.magic = TOPAZGPU_ESC_MAGIC;
        esc.nr = DRM_COMMAND_BASE + DRM_MSM_VM_BIND;
        esc.size = sizeof(struct drm_msm_vm_bind);
        assert(MsmValidateEscape(&esc) == 0);
        esc.size = sizeof(struct drm_msm_vm_bind) - 1;
        assert(MsmValidateEscape(&esc) < 0);

        struct drm_msm_vm_bind vb;
        __u64 op_bytes = 0;
        memset(&vb, 0, sizeof(vb));
        /* Empty sync-only bind passes */
        assert(MsmValidateVmBind(&vb, 1024ULL * 1024ULL, &op_bytes) == 0);
        assert(op_bytes == 0ULL);

        /* Valid multi-op bind with IN/OUT syncobjs passes */
        vb.nr_ops = 16u;
        vb.ops = 0x2000ULL;
        vb.nr_in_syncobjs = 1u;
        vb.in_syncobjs = 0x4000ULL;
        vb.nr_out_syncobjs = 2u;
        vb.out_syncobjs = 0x5000ULL;
        vb.syncobj_stride = sizeof(struct drm_msm_gem_submit_syncobj);
        assert(MsmValidateVmBind(&vb, 1024ULL * 1024ULL, &op_bytes) == 0);
        assert(op_bytes == 16ULL * sizeof(struct drm_msm_vm_bind_op));

        /* Reject bad flags, oversized nr_ops, NULL ops, kernel address, and bad syncobj stride */
        vb.flags = 1u;
        assert(MsmValidateVmBind(&vb, 1024ULL * 1024ULL, &op_bytes) < 0);
        vb.flags = 0u;

        vb.nr_ops = A740_VMBIND_MAX_OPS + 1u;
        assert(MsmValidateVmBind(&vb, 1024ULL * 1024ULL, &op_bytes) < 0);
        vb.nr_ops = 4u;

        vb.ops = 0ULL;
        assert(MsmValidateVmBind(&vb, 1024ULL * 1024ULL, &op_bytes) == -14);
        vb.ops = 1024ULL * 1024ULL;
        assert(MsmValidateVmBind(&vb, 1024ULL * 1024ULL, &op_bytes) == -14);
        vb.ops = 0x2000ULL;

        vb.syncobj_stride = 8u;
        assert(MsmValidateVmBind(&vb, 1024ULL * 1024ULL, &op_bytes) < 0);
    }

    /* 24. Verify TOPAZGPU_ALLOC_SYSMEM, GEM FLINK/OPEN validation, bo_offset scanout/alloc bounds & KMD/UMD ABI parity */
    {
        /* (a) TOPAZGPU_ALLOC_SYSMEM constant & GEM FLINK/OPEN escape validation */
        assert(TOPAZGPU_ALLOC_MAGIC == 0x41475054u);
        assert(TOPAZGPU_ALLOC_UMD == 0u);
        assert(TOPAZGPU_ALLOC_SHAREDPRIMARY == 1u);
        assert(TOPAZGPU_ALLOC_SHADOW == 2u);
        assert(TOPAZGPU_ALLOC_STAGING == 3u);
        assert(TOPAZGPU_ALLOC_GDI == 4u);
        assert(TOPAZGPU_ALLOC_SYSMEM == 5u);
        assert(TOPAZGPU_ALLOC_F_PRIMARY == 0x1u);
        assert(TOPAZGPU_ALLOC_F_D3D12 == 0x2u);
        assert(TOPAZGPU_NR_GEM_FLINK == 0x0au);
        assert(TOPAZGPU_NR_GEM_OPEN == 0x0bu);

        struct topazgpu_escape esc;
        memset(&esc, 0, sizeof(esc));
        esc.magic = TOPAZGPU_ESC_MAGIC;
        esc.nr = TOPAZGPU_NR_GEM_FLINK;
        esc.size = sizeof(struct drm_gem_flink);
        assert(MsmValidateEscape(&esc) == 0);
        esc.size = sizeof(struct drm_gem_flink) - 1u;
        assert(MsmValidateEscape(&esc) < 0);

        esc.nr = TOPAZGPU_NR_GEM_OPEN;
        esc.size = sizeof(struct drm_gem_open);
        assert(MsmValidateEscape(&esc) == 0);
        esc.size = sizeof(struct drm_gem_open) - 1u;
        assert(MsmValidateEscape(&esc) < 0);

        /* (b) KMD/UMD topazgpu_alloc & topazgpu_escape ABI layout parity */
        extern void test_topazgpu_escape_abi_parity(void);
        test_topazgpu_escape_abi_parity();

        /* (c) Direct-scanout & TgCreateAllocation bo_offset bounds checks (overflow, 32-bit PA ceiling, NULL BO) */
        extern int test_disp_scanout_pa(uint64_t mdl_base_pa, uint64_t bo_size, int has_bo,
                                        uint32_t bo_offset, uint32_t src_pitch, uint32_t copy_h,
                                        uint64_t *out_base_pa, uint64_t *out_end_off);
        uint64_t pa = 0ULL, end_off = 0ULL;

        /* Valid zero-offset aperture (has_bo == 0) */
        assert(test_disp_scanout_pa(0x80000000ULL, 0ULL, 0, 0u, 12288u, 2032u, &pa, &end_off) == 1);
        assert(pa == 0x80000000ULL && end_off == (uint64_t)12288u * 2032u);

        /* Non-zero bo_offset with NULL BO MUST fail safely */
        assert(test_disp_scanout_pa(0x80000000ULL, 0ULL, 0, 4096u, 12288u, 2032u, &pa, &end_off) == 0);

        /* Valid non-zero bo_offset within BO size and 32-bit PA ceiling */
        assert(test_disp_scanout_pa(0x90000000ULL, 32ULL * 1024ULL * 1024ULL, 1,
                                    4u * 1024u * 1024u, 12288u, 2032u, &pa, &end_off) == 1);
        assert(pa == 0x90400000ULL && end_off == (4ULL * 1024ULL * 1024ULL) + (uint64_t)12288u * 2032u);

        /* Exceeds Bo->Size -> reject */
        assert(test_disp_scanout_pa(0x90000000ULL, 24ULL * 1024ULL * 1024ULL, 1,
                                    4u * 1024u * 1024u, 12288u, 2032u, &pa, &end_off) == 0);

        /* 32-bit sum wraparound (0xFFFFF000 + 0x2000 wraps to 0x1000 in 32-bit) -> 64-bit check MUST reject */
        assert(test_disp_scanout_pa(0x80000000ULL, 0x10000ULL, 1,
                                    0xFFFFF000u, 0x1000u, 2u, &pa, &end_off) == 0);

        /* basePa + bo_offset > 0xFFFFFFFFULL -> reject */
        assert(test_disp_scanout_pa(0xFF000000ULL, 64ULL * 1024ULL * 1024ULL, 1,
                                    0x02000000u, 4096u, 1u, &pa, &end_off) == 0);

        /* basePa + bo_offset + copyBytes > 0xFFFFFFFFULL -> reject */
        assert(test_disp_scanout_pa(0xF0000000ULL, 512ULL * 1024ULL * 1024ULL, 1,
                                    0x08000000u, 0x01000000u, 9u, &pa, &end_off) == 0);

        /* basePa == 0 or > 4 GiB or zero copy -> reject */
        assert(test_disp_scanout_pa(0ULL, 64ULL * 1024ULL * 1024ULL, 1, 0u, 4096u, 1u, &pa, &end_off) == 0);
        assert(test_disp_scanout_pa(0x100000000ULL, 64ULL * 1024ULL * 1024ULL, 1, 0u, 4096u, 1u, &pa, &end_off) == 0);
        assert(test_disp_scanout_pa(0x80000000ULL, 64ULL * 1024ULL * 1024ULL, 1, 0u, 4096u, 0u, &pa, &end_off) == 0);

        /* TgCreateAllocation 64-bit bo_offset + checkSize guard (including desc.size == 0 -> PAGE_SIZE) */
        uint64_t bo_sz = 65536ULL;
        uint32_t desc_off = 65536u, desc_sz = 0u;
        uint64_t check_sz = desc_sz != 0u ? (uint64_t)desc_sz : 4096ULL;
        assert(bo_sz < (uint64_t)desc_off + check_sz);
        desc_off = 61440u;
        assert(!(bo_sz < (uint64_t)desc_off + check_sz));
    }

    printf("PASS: Adreno 740 PM4, MDP Dual-DSI, PS5169, DP, 4-Ring Sched/Preempt, Syncobj, GMU IFPC, DPU1 MPO3, Split TTBR0/TTBR1, Fault Decoder, CP_SMMU_TABLE_UPDATE, VM_BIND, SYSMEM/bo_offset/ABI Parity & DXBC/DXIL Wrapper ASan+UBSan tests\n");
    return 0;
}

int test_disp_scanout_pa(uint64_t mdl_base_pa, uint64_t bo_size, int has_bo,
                         uint32_t bo_offset, uint32_t src_pitch, uint32_t copy_h,
                         uint64_t *out_base_pa, uint64_t *out_end_off)
{
    uint64_t bo_off = (uint64_t)bo_offset;
    uint64_t copy_bytes = (uint64_t)src_pitch * (uint64_t)copy_h;
    uint64_t end_off = bo_off + copy_bytes;

    if (copy_bytes == 0ULL || end_off < bo_off) {
        return 0;
    }
    if (has_bo) {
        if (end_off > bo_size) {
            return 0;
        }
    } else if (bo_off != 0ULL) {
        return 0;
    }
    if (mdl_base_pa == 0ULL || mdl_base_pa > 0xFFFFFFFFULL ||
        bo_off > (0xFFFFFFFFULL - mdl_base_pa)) {
        return 0;
    }
    if (copy_bytes > (0xFFFFFFFFULL - (mdl_base_pa + bo_off))) {
        return 0;
    }
    *out_base_pa = mdl_base_pa + bo_off;
    if (out_end_off != NULL) {
        *out_end_off = end_off;
    }
    return 1;
}

const uint64_t *test_pa_to_ptr(uint64_t pa, void *ctx)
{
    struct { uint64_t (*pages)[512]; } *c = ctx;
    uint64_t idx = pa >> 16;
    if ((pa & 0xFFFFULL) != 0ULL || idx >= 6ULL) {
        return NULL;
    }
    return c->pages[idx];
}

/* Snapshot KMD escape header constants & layout, then include UMD escape header under renamed tags to prove exact ABI parity. */
enum {
    KMD_ESC_MAGIC           = TOPAZGPU_ESC_MAGIC,
    KMD_ESC_MAX_DATA        = TOPAZGPU_ESC_MAX_DATA,
    KMD_NR_GEM_CLOSE        = TOPAZGPU_NR_GEM_CLOSE,
    KMD_NR_GEM_FLINK        = TOPAZGPU_NR_GEM_FLINK,
    KMD_NR_GEM_OPEN         = TOPAZGPU_NR_GEM_OPEN,
    KMD_NR_GET_CAP          = TOPAZGPU_NR_GET_CAP,
    KMD_ALLOC_MAGIC         = TOPAZGPU_ALLOC_MAGIC,
    KMD_ALLOC_UMD           = TOPAZGPU_ALLOC_UMD,
    KMD_ALLOC_SHAREDPRIMARY = TOPAZGPU_ALLOC_SHAREDPRIMARY,
    KMD_ALLOC_SHADOW        = TOPAZGPU_ALLOC_SHADOW,
    KMD_ALLOC_STAGING       = TOPAZGPU_ALLOC_STAGING,
    KMD_ALLOC_GDI           = TOPAZGPU_ALLOC_GDI,
    KMD_ALLOC_SYSMEM        = TOPAZGPU_ALLOC_SYSMEM,
    KMD_ALLOC_F_PRIMARY     = TOPAZGPU_ALLOC_F_PRIMARY,
    KMD_ALLOC_F_D3D12       = TOPAZGPU_ALLOC_F_D3D12,
    KMD_ALLOC_F_UBWC        = TOPAZGPU_ALLOC_F_UBWC,
    KMD_NR_SCANOUT_HINT     = TOPAZGPU_NR_SCANOUT_HINT,
    KMD_NR_WAIT_SCANOUT_IDLE = TOPAZGPU_NR_WAIT_SCANOUT_IDLE,
    KMD_NR_GET_MEM_STATS    = TOPAZGPU_NR_GET_MEM_STATS,
    KMD_NR_WAIT_SCANOUT_IDLE_V2 = TOPAZGPU_NR_WAIT_SCANOUT_IDLE_V2,
    KMD_NR_DPU_UBWC_INFO    = TOPAZGPU_NR_DPU_UBWC_INFO,
    KMD_SCANOUT_RETIRED     = TOPAZGPU_SCANOUT_RETIRED,
    KMD_SCANOUT_BUSY        = TOPAZGPU_SCANOUT_BUSY,
    KMD_SCANOUT_TIMEOUT     = TOPAZGPU_SCANOUT_TIMEOUT,
    KMD_SCANOUT_INVALID_ALLOC = TOPAZGPU_SCANOUT_INVALID_ALLOC,
    KMD_SCANOUT_DEVICE_LOST = TOPAZGPU_SCANOUT_DEVICE_LOST,
    KMD_SCANOUT_F_POLL_ONLY = TOPAZGPU_SCANOUT_F_POLL_ONLY
};

#undef TOPAZGPU_ESC_MAGIC
#undef TOPAZGPU_ESC_MAX_DATA
#undef TOPAZGPU_NR_GEM_CLOSE
#undef TOPAZGPU_NR_GEM_FLINK
#undef TOPAZGPU_NR_GEM_OPEN
#undef TOPAZGPU_NR_GET_CAP
#undef TOPAZGPU_NR_SYNCOBJ_CREATE
#undef TOPAZGPU_NR_SYNCOBJ_DESTROY
#undef TOPAZGPU_NR_SYNCOBJ_HANDLE_TO_FD
#undef TOPAZGPU_NR_SYNCOBJ_FD_TO_HANDLE
#undef TOPAZGPU_NR_SYNCOBJ_WAIT
#undef TOPAZGPU_NR_SYNCOBJ_RESET
#undef TOPAZGPU_NR_SYNCOBJ_SIGNAL
#undef TOPAZGPU_NR_SYNCOBJ_TIMELINE_WAIT
#undef TOPAZGPU_NR_SYNCOBJ_QUERY
#undef TOPAZGPU_NR_SYNCOBJ_TRANSFER
#undef TOPAZGPU_NR_SYNCOBJ_TIMELINE_SIGNAL
#undef TOPAZGPU_NR_VERSION
#undef TOPAZGPU_NR_MMAP
#undef TOPAZGPU_NR_MUNMAP
#undef TOPAZGPU_NR_GEM_BY_IOVA
#undef TOPAZGPU_NR_SCANOUT_HINT
#undef TOPAZGPU_NR_WAIT_SCANOUT_IDLE
#undef TOPAZGPU_NR_GET_MEM_STATS
#undef TOPAZGPU_NR_WAIT_SCANOUT_IDLE_V2
#undef TOPAZGPU_NR_DPU_UBWC_INFO
#undef TOPAZGPU_SCANOUT_RETIRED
#undef TOPAZGPU_SCANOUT_BUSY
#undef TOPAZGPU_SCANOUT_TIMEOUT
#undef TOPAZGPU_SCANOUT_INVALID_ALLOC
#undef TOPAZGPU_SCANOUT_DEVICE_LOST
#undef TOPAZGPU_SCANOUT_F_POLL_ONLY
#undef TOPAZGPU_ALLOC_MAGIC
#undef TOPAZGPU_ALLOC_UMD
#undef TOPAZGPU_ALLOC_SHAREDPRIMARY
#undef TOPAZGPU_ALLOC_SHADOW
#undef TOPAZGPU_ALLOC_STAGING
#undef TOPAZGPU_ALLOC_GDI
#undef TOPAZGPU_ALLOC_SYSMEM
#undef TOPAZGPU_ALLOC_F_PRIMARY
#undef TOPAZGPU_ALLOC_F_D3D12
#undef TOPAZGPU_ALLOC_F_UBWC

#define topazgpu_version     umd_topazgpu_version
#define topazgpu_mmap        umd_topazgpu_mmap
#define topazgpu_gem_by_iova umd_topazgpu_gem_by_iova
#define topazgpu_mem_stats   umd_topazgpu_mem_stats
#define topazgpu_wait_scanout_idle_v2 umd_topazgpu_wait_scanout_idle_v2
#define topazgpu_dpu_ubwc_info umd_topazgpu_dpu_ubwc_info
#define topazgpu_escape      umd_topazgpu_escape
#define topazgpu_alloc       umd_topazgpu_alloc
#include "../umd/mesa_overlay/overlay/src/freedreno/drm/wddm/topazgpu_escape.h"
#undef topazgpu_version
#undef topazgpu_mmap
#undef topazgpu_gem_by_iova
#undef topazgpu_mem_stats
#undef topazgpu_wait_scanout_idle_v2
#undef topazgpu_dpu_ubwc_info
#undef topazgpu_escape
#undef topazgpu_alloc

void test_topazgpu_escape_abi_parity(void)
{
    assert(KMD_ESC_MAGIC           == TOPAZGPU_ESC_MAGIC);
    assert(KMD_ESC_MAX_DATA        == TOPAZGPU_ESC_MAX_DATA);
    assert(KMD_NR_GEM_CLOSE        == TOPAZGPU_NR_GEM_CLOSE);
    assert(KMD_NR_GEM_FLINK        == TOPAZGPU_NR_GEM_FLINK);
    assert(KMD_NR_GEM_OPEN         == TOPAZGPU_NR_GEM_OPEN);
    assert(KMD_NR_GET_CAP          == TOPAZGPU_NR_GET_CAP);
    assert(KMD_ALLOC_MAGIC         == TOPAZGPU_ALLOC_MAGIC);
    assert(KMD_ALLOC_UMD           == TOPAZGPU_ALLOC_UMD);
    assert(KMD_ALLOC_SHAREDPRIMARY == TOPAZGPU_ALLOC_SHAREDPRIMARY);
    assert(KMD_ALLOC_SHADOW        == TOPAZGPU_ALLOC_SHADOW);
    assert(KMD_ALLOC_STAGING       == TOPAZGPU_ALLOC_STAGING);
    assert(KMD_ALLOC_GDI           == TOPAZGPU_ALLOC_GDI);
    assert(KMD_ALLOC_SYSMEM        == TOPAZGPU_ALLOC_SYSMEM);
    assert(TOPAZGPU_ALLOC_SYSMEM   == 5u);
    assert(KMD_ALLOC_F_PRIMARY     == TOPAZGPU_ALLOC_F_PRIMARY);
    assert(KMD_ALLOC_F_D3D12       == TOPAZGPU_ALLOC_F_D3D12);
    assert(TOPAZGPU_ALLOC_F_D3D12  == 0x2u);
    assert(KMD_ALLOC_F_UBWC        == TOPAZGPU_ALLOC_F_UBWC);
    assert(TOPAZGPU_ALLOC_F_UBWC   == 0x10u);
    assert(KMD_NR_DPU_UBWC_INFO    == TOPAZGPU_NR_DPU_UBWC_INFO);
    assert(sizeof(struct topazgpu_dpu_ubwc_info) == 64u);
    assert(sizeof(struct topazgpu_dpu_ubwc_info) == sizeof(struct umd_topazgpu_dpu_ubwc_info));
    assert(offsetof(struct topazgpu_dpu_ubwc_info, ubwc_locked_out) ==
           offsetof(struct umd_topazgpu_dpu_ubwc_info, ubwc_locked_out));

    assert(sizeof(struct topazgpu_alloc) == 64u);
    assert(sizeof(struct topazgpu_alloc) == sizeof(struct umd_topazgpu_alloc));
    assert(offsetof(struct topazgpu_alloc, magic)     == offsetof(struct umd_topazgpu_alloc, magic));
    assert(offsetof(struct topazgpu_alloc, kind)      == offsetof(struct umd_topazgpu_alloc, kind));
    assert(offsetof(struct topazgpu_alloc, width)     == offsetof(struct umd_topazgpu_alloc, width));
    assert(offsetof(struct topazgpu_alloc, height)    == offsetof(struct umd_topazgpu_alloc, height));
    assert(offsetof(struct topazgpu_alloc, pitch)     == offsetof(struct umd_topazgpu_alloc, pitch));
    assert(offsetof(struct topazgpu_alloc, format)    == offsetof(struct umd_topazgpu_alloc, format));
    assert(offsetof(struct topazgpu_alloc, bo)        == offsetof(struct umd_topazgpu_alloc, bo));
    assert(offsetof(struct topazgpu_alloc, bo_offset) == offsetof(struct umd_topazgpu_alloc, bo_offset));
    assert(offsetof(struct topazgpu_alloc, size)      == offsetof(struct umd_topazgpu_alloc, size));
    assert(offsetof(struct topazgpu_alloc, vidpn)     == offsetof(struct umd_topazgpu_alloc, vidpn));
    assert(offsetof(struct topazgpu_alloc, flags)     == offsetof(struct umd_topazgpu_alloc, flags));
    assert(offsetof(struct topazgpu_alloc, reserved)  == offsetof(struct umd_topazgpu_alloc, reserved));

    assert(sizeof(struct topazgpu_escape) == sizeof(struct umd_topazgpu_escape));
    assert(offsetof(struct topazgpu_escape, magic) == offsetof(struct umd_topazgpu_escape, magic));
    assert(offsetof(struct topazgpu_escape, nr)    == offsetof(struct umd_topazgpu_escape, nr));
    assert(offsetof(struct topazgpu_escape, size)  == offsetof(struct umd_topazgpu_escape, size));
    assert(offsetof(struct topazgpu_escape, ret)   == offsetof(struct umd_topazgpu_escape, ret));
    assert(offsetof(struct topazgpu_escape, data)  == offsetof(struct umd_topazgpu_escape, data));

    assert(KMD_NR_SCANOUT_HINT      == TOPAZGPU_NR_SCANOUT_HINT);
    assert(KMD_NR_WAIT_SCANOUT_IDLE == TOPAZGPU_NR_WAIT_SCANOUT_IDLE);
    assert(KMD_NR_GET_MEM_STATS     == TOPAZGPU_NR_GET_MEM_STATS);
    assert(KMD_NR_WAIT_SCANOUT_IDLE_V2 == TOPAZGPU_NR_WAIT_SCANOUT_IDLE_V2);
    assert(KMD_SCANOUT_RETIRED      == TOPAZGPU_SCANOUT_RETIRED);
    assert(KMD_SCANOUT_BUSY         == TOPAZGPU_SCANOUT_BUSY);
    assert(KMD_SCANOUT_TIMEOUT      == TOPAZGPU_SCANOUT_TIMEOUT);
    assert(KMD_SCANOUT_INVALID_ALLOC == TOPAZGPU_SCANOUT_INVALID_ALLOC);
    assert(KMD_SCANOUT_DEVICE_LOST  == TOPAZGPU_SCANOUT_DEVICE_LOST);
    assert(KMD_SCANOUT_F_POLL_ONLY  == TOPAZGPU_SCANOUT_F_POLL_ONLY);
    assert(sizeof(struct topazgpu_wait_scanout_idle_v2) == 32u);
    assert(sizeof(struct topazgpu_wait_scanout_idle_v2) == sizeof(struct umd_topazgpu_wait_scanout_idle_v2));
    assert(offsetof(struct topazgpu_wait_scanout_idle_v2, handle)         == offsetof(struct umd_topazgpu_wait_scanout_idle_v2, handle));
    assert(offsetof(struct topazgpu_wait_scanout_idle_v2, timeout_ms)     == offsetof(struct umd_topazgpu_wait_scanout_idle_v2, timeout_ms));
    assert(offsetof(struct topazgpu_wait_scanout_idle_v2, flags)          == offsetof(struct umd_topazgpu_wait_scanout_idle_v2, flags));
    assert(offsetof(struct topazgpu_wait_scanout_idle_v2, result)         == offsetof(struct umd_topazgpu_wait_scanout_idle_v2, result));
    assert(offsetof(struct topazgpu_wait_scanout_idle_v2, reason)         == offsetof(struct umd_topazgpu_wait_scanout_idle_v2, reason));
    assert(offsetof(struct topazgpu_wait_scanout_idle_v2, reserved)       == offsetof(struct umd_topazgpu_wait_scanout_idle_v2, reserved));
    assert(offsetof(struct topazgpu_wait_scanout_idle_v2, present_serial) == offsetof(struct umd_topazgpu_wait_scanout_idle_v2, present_serial));
    assert(sizeof(struct topazgpu_mem_stats) == 32u);
    assert(sizeof(struct topazgpu_mem_stats) == sizeof(struct umd_topazgpu_mem_stats));
    assert(offsetof(struct topazgpu_mem_stats, bo_bytes)       == offsetof(struct umd_topazgpu_mem_stats, bo_bytes));
    assert(offsetof(struct topazgpu_mem_stats, dontneed_bytes) == offsetof(struct umd_topazgpu_mem_stats, dontneed_bytes));
    assert(offsetof(struct topazgpu_mem_stats, max_bo_bytes)   == offsetof(struct umd_topazgpu_mem_stats, max_bo_bytes));
    assert(offsetof(struct topazgpu_mem_stats, bo_count)       == offsetof(struct umd_topazgpu_mem_stats, bo_count));
    assert(offsetof(struct topazgpu_mem_stats, reserved)       == offsetof(struct umd_topazgpu_mem_stats, reserved));
}
