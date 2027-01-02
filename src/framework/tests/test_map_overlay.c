/* SPDX-License-Identifier: MIT
 * Standalone offline unit tests for v3mf.map_overlay.v1.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/map_overlay.c"

static const HMODULE kOwnerA = (HMODULE)(uintptr_t)0xA001u;
static const HMODULE kOwnerB = (HMODULE)(uintptr_t)0xB002u;

static HMODULE g_caller_mod = NULL;
static int g_caller_grant = 0;

static HMODULE test_caller(void) {
    return g_caller_grant ? g_caller_mod : NULL;
}

typedef struct FakeOverlayBackend {
    int      attach_calls;
    int      detach_calls;
    int      upload_calls;
    int      hide_calls;
    int      validate_calls;
    int      fail_next_uploads;
    int      reject_odd_leases;
    uint64_t fake_clock_us;
    uint64_t upload_cost_us;
    /* Tracks retired slots to assert zero overwrite / zero teardown after device loss. */
    uint8_t  retired_guard[V3MF_MAP_ARROW_POOL_CAPACITY];
    void    *tokens[V3MF_MAP_ARROW_POOL_CAPACITY];
    uintptr_t next_token;
} FakeOverlayBackend;

static int fb_attach(void *ctx) {
    FakeOverlayBackend *fb = (FakeOverlayBackend *)ctx;
    ++fb->attach_calls;
    return V3MF_OK;
}

static void fb_detach(void *ctx) {
    FakeOverlayBackend *fb = (FakeOverlayBackend *)ctx;
    ++fb->detach_calls;
}

static int fb_upload(uint32_t slot_index, const V3MF_ArrowDesc *desc,
                     void **io_native_token, void *ctx) {
    (void)desc;
    FakeOverlayBackend *fb = (FakeOverlayBackend *)ctx;
    assert(slot_index < V3MF_MAP_ARROW_POOL_CAPACITY);
    /* Iron law: a permanently retired device-lost slot must NEVER be overwritten! */
    assert(fb->retired_guard[slot_index] == 0);
    ++fb->upload_calls;
    fb->fake_clock_us += fb->upload_cost_us;
    if (fb->fail_next_uploads > 0) {
        --fb->fail_next_uploads;
        return V3MF_EFAIL;
    }
    if (*io_native_token == NULL) {
        ++fb->next_token;
        *io_native_token = (void *)(uintptr_t)(0x100000u + fb->next_token);
    }
    fb->tokens[slot_index] = *io_native_token;
    return V3MF_OK;
}

static void fb_hide(uint32_t slot_index, void *native_token, void *ctx) {
    FakeOverlayBackend *fb = (FakeOverlayBackend *)ctx;
    assert(slot_index < V3MF_MAP_ARROW_POOL_CAPACITY);
    /* Iron law: retired slots must NEVER be hidden/destroyed after device loss! */
    assert(fb->retired_guard[slot_index] == 0);
    assert(native_token == fb->tokens[slot_index]);
    ++fb->hide_calls;
}

static int fb_validate(uint32_t slot_index, void *native_token,
                       uint64_t new_session_gen, void *ctx) {
    (void)new_session_gen;
    FakeOverlayBackend *fb = (FakeOverlayBackend *)ctx;
    assert(slot_index < V3MF_MAP_ARROW_POOL_CAPACITY);
    assert(fb->retired_guard[slot_index] == 0);
    assert(native_token == fb->tokens[slot_index]);
    ++fb->validate_calls;
    if (fb->reject_odd_leases && (slot_index & 1u) != 0u) {
        fb->retired_guard[slot_index] = 1u;
        return 0;
    }
    return 1;
}

static uint64_t fb_now_us(void *ctx) {
    const FakeOverlayBackend *fb = (const FakeOverlayBackend *)ctx;
    return fb->fake_clock_us;
}

static V3MF_ArrowDesc make_arrow(const char *style, float x0, float x1, uint64_t sgen,
                                 V3MF_MapPoint pts[2]) {
    pts[0].x = x0; pts[0].y = 1.0f; pts[0].z = 2.0f;
    pts[1].x = x1; pts[1].y = 3.0f; pts[1].z = 4.0f;
    V3MF_ArrowDesc d;
    memset(&d, 0, sizeof(d));
    d.struct_size = (uint32_t)sizeof(d);
    d.flags = V3MF_ARROW_FLAG_VISIBLE | V3MF_ARROW_FLAG_ANIMATED;
    d.style_name = style;
    d.rgba = 0x33AAFFCCu;
    d.width = 2.5f;
    d.move_length = 12.0f;
    d.animation_length = 4.0f;
    d.clip_length = 0.5f;
    d.point_count = 2u;
    d.points = pts;
    d.session_gen = sgen;
    return d;
}

/* ---- ABI & getter tests ---- */

static V3MF_MapOverlay g_abi_table;

static const void *abi_lookup(const char *name) {
    return (name && strcmp(name, V3MF_MAP_OVERLAY_SERVICE) == 0) ? &g_abi_table : NULL;
}

static void test_abi_and_lazy_zero_alloc(void) {
    V3MF_API api;
    memset(&api, 0, sizeof(api));
    v3mf_map_overlay_start(&api, test_caller);

    const V3MF_MapOverlay *mo = v3mf_map_overlay_service();
    assert(mo != NULL && v3mf_map_overlay_valid(mo));
    g_abi_table = *mo;
    api.struct_size = (uint32_t)sizeof(api);
    api.get_service = abi_lookup;
    assert(v3mf_map_overlay_get(&api) == &g_abi_table);

    g_abi_table.abi_version = 99u;
    assert(v3mf_map_overlay_get(&api) == NULL);
    g_abi_table.abi_version = V3MF_MAP_OVERLAY_VERSION;

    /* Zero usage: zero allocation, zero backend attach. */
    assert(v3mf_map_overlay_pool_allocated() == 0);
    assert(v3mf_map_overlay_backend_attached() == 0);

    V3MF_MapOverlayStats st;
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.capacity == V3MF_MAP_ARROW_POOL_CAPACITY);
    assert(st.active_slots == 0 && st.retired_slots == 0 && st.pending == 0);
    assert(v3mf_map_overlay_pool_allocated() == 0);

    /* Empty batch still avoids allocation. */
    g_caller_grant = 1;
    g_caller_mod = kOwnerA;
    V3MF_ArrowViewBatch empty_batch;
    memset(&empty_batch, 0, sizeof(empty_batch));
    empty_batch.struct_size = (uint32_t)sizeof(empty_batch);
    empty_batch.view_id = 1u;
    empty_batch.count = 0u;
    assert(mo->submit_view_batch(&empty_batch, NULL) == V3MF_OK);
    assert(v3mf_map_overlay_pool_allocated() == 0);

    /* Unauthorized call rejected without allocating. */
    g_caller_grant = 0;
    V3MF_MapPoint pts[2];
    V3MF_ArrowDesc desc = make_arrow("trade_route", 0.0f, 10.0f, 1u, pts);
    V3MF_ArrowHandle h = 0;
    assert(mo->acquire_arrow(&desc, &h) == V3MF_EPERM);
    assert(v3mf_map_overlay_pool_allocated() == 0);

    v3mf_map_overlay_stop();
}

static void test_quota_8192_and_device_lost_permanent_retire(void) {
    static FakeOverlayBackend fb;
    memset(&fb, 0, sizeof(fb));
    V3mfMapOverlayBackend be = {
        (uint32_t)sizeof(V3mfMapOverlayBackend),
        fb_attach, fb_detach, fb_upload, fb_hide, fb_validate, fb_now_us, &fb
    };

    v3mf_map_overlay_start(NULL, test_caller);
    v3mf_map_overlay_set_backend(&be);
    const V3MF_MapOverlay *mo = v3mf_map_overlay_service();

    g_caller_grant = 1;
    g_caller_mod = kOwnerA;

    /* Allocate full 8,192 capacity and verify 8,193rd returns V3MF_EQUOTA. */
    static V3MF_ArrowHandle handles[V3MF_MAP_ARROW_POOL_CAPACITY];
    V3MF_MapPoint pts[2];
    for (uint32_t i = 0; i < V3MF_MAP_ARROW_POOL_CAPACITY; ++i) {
        V3MF_ArrowDesc d = make_arrow("supply_line", (float)i, (float)(i + 1u), 1u, pts);
        assert(mo->acquire_arrow(&d, &handles[i]) == V3MF_OK);
        assert(handles[i] != 0u);
    }
    assert(v3mf_map_overlay_pool_allocated() == 1);
    assert(fb.attach_calls == 1);

    V3MF_ArrowDesc overflow_desc = make_arrow("supply_line", 9999.0f, 10000.0f, 1u, pts);
    V3MF_ArrowHandle overflow_h = 0;
    assert(mo->acquire_arrow(&overflow_desc, &overflow_h) == V3MF_EQUOTA);
    assert(overflow_h == 0u);

    V3MF_MapOverlayStats st;
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.capacity == 8192u && st.active_slots == 8192u && st.retired_slots == 0u && st.dropped == 1u);

    /* Now reset cleanly for a fresh device-loss permanent-retire test with 3,000 materialized slots. */
    v3mf_map_overlay_stop();
    memset(&fb, 0, sizeof(fb));
    v3mf_map_overlay_start(NULL, test_caller);
    v3mf_map_overlay_set_backend(&be);
    mo = v3mf_map_overlay_service();

    for (uint32_t i = 0; i < 3000u; ++i) {
        V3MF_ArrowDesc d = make_arrow("trade_route", (float)i, (float)(i + 2u), 1u, pts);
        assert(mo->acquire_arrow(&d, &handles[i]) == V3MF_OK);
    }
    /* Release 1,000 of those on the same device: they still hold dead-device native objects. */
    for (uint32_t i = 0; i < 1000u; ++i) {
        assert(mo->release_arrow(handles[i]) == V3MF_OK);
    }
    int hides_before_loss = fb.hide_calls;
    assert(hides_before_loss == 1000);

    /* Guard all 3,000 materialized slot indices before triggering device lost. */
    for (uint32_t i = 0; i < 3000u; ++i) {
        uint32_t sidx = (uint32_t)(handles[i] & 0xFFFFFFFFu);
        fb.retired_guard[sidx] = 1u;
    }

    assert(mo->notify_device_lost() == V3MF_OK);
    /* Must NOT call hide_arrow on device loss! */
    assert(fb.hide_calls == hides_before_loss);

    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 0u);
    assert(st.retired_slots == 3000u);

    /* Old handle is permanently invalid. */
    V3MF_ArrowDesc upd = make_arrow("trade_route", 50.0f, 60.0f, 1u, pts);
    assert(mo->update_arrow(handles[1500], &upd) == V3MF_ENOTFOUND);
    assert(mo->release_arrow(handles[1500]) == V3MF_ENOTFOUND);

    /* Subsequent session reset and clear_owner NEVER reclaim retired slots. */
    assert(mo->notify_session_reset(2u) == V3MF_OK);
    assert(mo->clear_owner() == V3MF_OK);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.retired_slots == 3000u);

    /* Remaining lifetime capacity is strictly 8192 - 3000 = 5192; zero retired slots overwritten. */
    for (uint32_t i = 0; i < 5192u; ++i) {
        V3MF_ArrowDesc d = make_arrow("new_device_arrow", (float)i, (float)(i + 5u), 2u, pts);
        V3MF_ArrowHandle nh = 0;
        assert(mo->acquire_arrow(&d, &nh) == V3MF_OK);
        uint32_t sidx = (uint32_t)(nh & 0xFFFFFFFFu);
        assert(fb.retired_guard[sidx] == 0u);
    }
    V3MF_ArrowDesc over2 = make_arrow("new_device_arrow", 1.0f, 2.0f, 2u, pts);
    V3MF_ArrowHandle oh2 = 0;
    assert(mo->acquire_arrow(&over2, &oh2) == V3MF_EQUOTA);

    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 5192u && st.retired_slots == 3000u);

    v3mf_map_overlay_stop();
}

static void test_same_device_session_reset_and_lease_validation(void) {
    static FakeOverlayBackend fb;
    memset(&fb, 0, sizeof(fb));
    fb.reject_odd_leases = 1;
    V3mfMapOverlayBackend be = {
        (uint32_t)sizeof(V3mfMapOverlayBackend),
        fb_attach, fb_detach, fb_upload, fb_hide, fb_validate, fb_now_us, &fb
    };

    v3mf_map_overlay_start(NULL, test_caller);
    v3mf_map_overlay_set_backend(&be);
    const V3MF_MapOverlay *mo = v3mf_map_overlay_service();

    g_caller_grant = 1;
    g_caller_mod = kOwnerA;

    V3MF_MapPoint pts[2];
    void *orig_tokens[20];
    for (uint32_t i = 0; i < 20u; ++i) {
        V3MF_ArrowDesc d = make_arrow("frontline", (float)i, (float)(i + 1u), 1u, pts);
        V3MF_ArrowHandle h = 0;
        assert(mo->acquire_arrow(&d, &h) == V3MF_OK);
        uint32_t sidx = (uint32_t)(h & 0xFFFFFFFFu);
        assert(sidx == i);
        orig_tokens[i] = fb.tokens[sidx];
    }

    /* Same-device session reset moves slots to reusable with lease validation pending. */
    assert(mo->notify_session_reset(2u) == V3MF_OK);
    /* Stale/out-of-order reset rejected. */
    assert(mo->notify_session_reset(1u) == V3MF_EBUSY);

    V3MF_MapOverlayStats st;
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 0u && st.retired_slots == 0u);

    /* Stale session_gen in desc rejected. */
    V3MF_ArrowDesc stale = make_arrow("frontline", 0.0f, 1.0f, 1u, pts);
    V3MF_ArrowHandle sh = 0;
    assert(mo->acquire_arrow(&stale, &sh) == V3MF_EBUSY);

    /* Acquire 10 new arrows: 10 even slots pass lease validation and reuse their exact token;
     * 10 odd slots fail lease validation and are permanently retired! */
    for (uint32_t i = 0; i < 10u; ++i) {
        V3MF_ArrowDesc d = make_arrow("frontline_v2", (float)i, (float)(i + 2u), 2u, pts);
        V3MF_ArrowHandle h = 0;
        assert(mo->acquire_arrow(&d, &h) == V3MF_OK);
        uint32_t sidx = (uint32_t)(h & 0xFFFFFFFFu);
        assert((sidx & 1u) == 0u && sidx < 20u);
        assert(fb.tokens[sidx] == orig_tokens[sidx]);
    }
    assert(mo->query_stats(&st) == V3MF_OK);
    /* Specifically: scanning 0..18 validates even 0,2,4,6,8,10,12,14,16,18 (10 slots) and
     * rejects odd 1,3,5,7,9,11,13,15,17 (9 slots); slot 19 gets validated on the 11th acquire. */
    assert(st.active_slots == 10u && st.retired_slots == 9u);
    V3MF_ArrowDesc eleventh = make_arrow("frontline_v2", 99.0f, 100.0f, 2u, pts);
    V3MF_ArrowHandle h11 = 0;
    assert(mo->acquire_arrow(&eleventh, &h11) == V3MF_OK);
    assert((uint32_t)(h11 & 0xFFFFFFFFu) == 20u);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.retired_slots == 10u && st.active_slots == 11u);

    v3mf_map_overlay_stop();
}

static void test_view_batch_budget_cache_and_isolation(void) {
    static FakeOverlayBackend fb;
    memset(&fb, 0, sizeof(fb));
    V3mfMapOverlayBackend be = {
        (uint32_t)sizeof(V3mfMapOverlayBackend),
        fb_attach, fb_detach, fb_upload, fb_hide, fb_validate, fb_now_us, &fb
    };

    v3mf_map_overlay_start(NULL, test_caller);
    v3mf_map_overlay_set_backend(&be);
    const V3MF_MapOverlay *mo = v3mf_map_overlay_service();

    g_caller_grant = 1;
    g_caller_mod = kOwnerA;

    /* Prepare 40 distinct arrows for Owner A view 7; default cold build cap = 16/frame. */
    V3MF_MapPoint pts[40][2];
    V3MF_ArrowDesc descs[40];
    V3MF_ArrowHandle out[40];
    for (uint32_t i = 0; i < 40u; ++i) {
        descs[i] = make_arrow("logistics_flow", (float)i, (float)(i + 10u), 1u, pts[i]);
    }

    V3MF_ArrowViewBatch batch;
    memset(&batch, 0, sizeof(batch));
    batch.struct_size = (uint32_t)sizeof(batch);
    batch.view_id = 7u;
    batch.count = 40u;
    batch.descs = descs;
    batch.session_gen = 1u;

    /* Frame 1: builds 16, defers 24. */
    assert(mo->submit_view_batch(&batch, out) == V3MF_OK);
    for (uint32_t i = 0; i < 16u; ++i) assert(out[i] != 0u);
    for (uint32_t i = 16u; i < 40u; ++i) assert(out[i] == 0u);

    V3MF_MapOverlayStats st;
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 16u && st.pending == 24u && st.hits == 0u);
    assert(fb.upload_calls == 16);

    /* Frame 2: 16 cache hits + 16 new cold builds, 8 pending. */
    assert(mo->submit_view_batch(&batch, out) == V3MF_OK);
    for (uint32_t i = 0; i < 32u; ++i) assert(out[i] != 0u);
    for (uint32_t i = 32u; i < 40u; ++i) assert(out[i] == 0u);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 32u && st.pending == 8u && st.hits == 16u);
    assert(fb.upload_calls == 32);

    /* Frame 3: 32 hits + 8 cold builds, 0 pending. */
    assert(mo->submit_view_batch(&batch, out) == V3MF_OK);
    for (uint32_t i = 0; i < 40u; ++i) assert(out[i] != 0u);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 40u && st.pending == 0u && st.hits == 48u);
    assert(fb.upload_calls == 40);

    /* Frame 4: shrink view from 40 to 10 arrows -> 30 stale arrows released back to reusable pool. */
    int hides_before_shrink = fb.hide_calls;
    batch.count = 10u;
    assert(mo->submit_view_batch(&batch, out) == V3MF_OK);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 10u && st.pending == 0u && st.retired_slots == 0u);
    assert(fb.hide_calls == hides_before_shrink + 30);

    /* Restore all 40 arrows across 2 frames for subsequent isolation assertions. */
    batch.count = 40u;
    assert(mo->submit_view_batch(&batch, out) == V3MF_OK);
    assert(mo->submit_view_batch(&batch, out) == V3MF_OK);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 40u && st.pending == 0u);

    /* Time budget check for Owner B view 1: 700us per upload with 2000us budget -> 3 built/frame. */
    g_caller_mod = kOwnerB;
    fb.upload_cost_us = 700u;
    V3MF_MapPoint bpts[10][2];
    V3MF_ArrowDesc bdescs[10];
    V3MF_ArrowHandle bout[10];
    for (uint32_t i = 0; i < 10u; ++i) {
        bdescs[i] = make_arrow("rail_flow", (float)(i + 100u), (float)(i + 120u), 1u, bpts[i]);
    }
    V3MF_ArrowViewBatch bbatch;
    memset(&bbatch, 0, sizeof(bbatch));
    bbatch.struct_size = (uint32_t)sizeof(bbatch);
    bbatch.view_id = 1u;
    bbatch.count = 10u;
    bbatch.max_cold_builds = 16u;
    bbatch.frame_budget_us = 2000u;
    bbatch.descs = bdescs;
    bbatch.session_gen = 1u;

    assert(mo->submit_view_batch(&bbatch, bout) == V3MF_OK);
    /* Upload #1: 700us (<2000), #2: 1400us (<2000), #3: 2100us (>=2000 -> stops before #4). */
    assert(bout[0] != 0u && bout[1] != 0u && bout[2] != 0u && bout[3] == 0u);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 43u && st.pending == 7u);

    /* Cross-plugin ownership enforcement: Owner B cannot update or release Owner A's handle! */
    assert(mo->update_arrow(out[0], &bdescs[0]) == V3MF_EPERM);
    assert(mo->release_arrow(out[0]) == V3MF_EPERM);

    /* Backend upload failure increments stats.failures without leaking active slots. */
    fb.upload_cost_us = 0u;
    fb.fail_next_uploads = 1;
    V3MF_ArrowHandle fh = 0;
    assert(mo->acquire_arrow(&bdescs[9], &fh) == V3MF_EFAIL);
    assert(fh == 0u);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.failures == 1u && st.active_slots == 43u);

    /* Owner A fault/disable clears all 40 Owner A slots while keeping Owner B's 3 slots & 7 pending intact. */
    v3mf_map_overlay_disable(kOwnerA);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 3u && st.pending == 7u);

    /* Owner B clear_owner cleans up remaining state. */
    assert(mo->clear_owner() == V3MF_OK);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.active_slots == 0u && st.pending == 0u);

    /* Failing backend uploads MUST still consume the per-frame cold-build budget
     * (<=16 attempts/frame), preventing a single-frame retry storm on 40 arrows. */
    int uploads_before_fail_storm = fb.upload_calls;
    uint64_t failures_before_storm = st.failures;
    fb.fail_next_uploads = 40;
    g_caller_mod = kOwnerA;
    batch.count = 40u;
    batch.max_cold_builds = 16u;
    batch.frame_budget_us = 200000u;
    assert(mo->submit_view_batch(&batch, out) == V3MF_OK);
    assert(fb.upload_calls == uploads_before_fail_storm + 16);
    assert(mo->query_stats(&st) == V3MF_OK);
    assert(st.failures == failures_before_storm + 16u);
    assert(st.active_slots == 0u && st.pending == 24u);
    fb.fail_next_uploads = 0;

    /* Invalid descriptor (NaN width) rejected cleanly. */
    V3MF_ArrowDesc bad = bdescs[0];
    uint32_t nan_bits = 0x7FC00000u;
    memcpy(&bad.width, &nan_bits, sizeof(bad.width));
    assert(mo->acquire_arrow(&bad, &fh) == V3MF_EARG);

    v3mf_map_overlay_stop();
}

int main(void) {
    test_abi_and_lazy_zero_alloc();
    test_quota_8192_and_device_lost_permanent_retire();
    test_same_device_session_reset_and_lease_validation();
    test_view_batch_budget_cache_and_isolation();
    printf("test_map_overlay: ALL PASSED\n");
    return 0;
}
