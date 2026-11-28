// SPDX-License-Identifier: Apache-2.0
#include "core/osp/fixtures.hpp"
#include "test_framework.hpp"

using namespace osp;

TEST_CASE(fixture_provenance_declares_synthetic_data) {
    const Dataset ds = make_synthetic_dataset();
    CHECK(ds.provenance.find("synthetic") != std::string::npos);
    CHECK(ds.provenance.find("not chemistry predictions") != std::string::npos);
    CHECK_EQ(ds.name, "synthetic-fixture-v1");
}

TEST_CASE(fixture_covers_all_stereo_statuses) {
    const Dataset ds = make_synthetic_dataset();
    bool absent = false, specified = false, unspecified = false, unknown = false;
    for (const auto& m : ds.molecules) {
        switch (m.stereo) {
            case StereoStatus::Absent: absent = true; break;
            case StereoStatus::Specified: specified = true; break;
            case StereoStatus::Unspecified: unspecified = true; break;
            case StereoStatus::Unknown: unknown = true; break;
        }
        CHECK(m.stereo_contract_ok());
    }
    CHECK(absent && specified && unspecified && unknown);
}

TEST_CASE(fixture_route_facts_keep_unknowns_explicit) {
    const Dataset ds = make_synthetic_dataset();
    const Route* rc = nullptr;
    for (const auto& r : ds.routes)
        if (r.id == "route-c") rc = &r;
    CHECK(rc != nullptr);
    const RouteFacts f = compute_route_facts(ds, *rc);
    CHECK(!f.total_cost_usd.known());   // ligand cost unknown
    CHECK(!f.total_energy_kj.known());  // coupling energy unknown
    CHECK_EQ(f.unknown_cost_fields, 1);
    CHECK_EQ(f.unknown_energy_fields, 1);
    CHECK_EQ(f.step_count, 2);

    const Route* ra = nullptr;
    for (const auto& r : ds.routes)
        if (r.id == "route-a") ra = &r;
    const RouteFacts fa = compute_route_facts(ds, *ra);
    CHECK(fa.total_cost_usd.known());
    CHECK(*fa.total_cost_usd.value > 22.4 && *fa.total_cost_usd.value < 22.5);
    CHECK(fa.unknown_hazard_reagents == 1);  // base has unknown hazard
    CHECK(!fa.any_caution_hazard);
}

TEST_CASE(fixture_hazard_statuses_cover_all_three) {
    const Dataset ds = make_synthetic_dataset();
    bool safer = false, caution = false, unknown = false;
    for (const auto& r : ds.reagents) {
        if (r.hazard == HazardStatus::ScreenedSafer) safer = true;
        if (r.hazard == HazardStatus::ScreenedCaution) caution = true;
        if (r.hazard == HazardStatus::Unknown) unknown = true;
    }
    CHECK(safer && caution && unknown);
}
