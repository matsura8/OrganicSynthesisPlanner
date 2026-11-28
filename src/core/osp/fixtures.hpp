// Organic Synthesis Planner - synthetic fixture dataset (first draft).
// SPDX-License-Identifier: Apache-2.0
//
// Every molecule, reagent, step, cost, energy and hazard value in this file
// is ILLUSTRATIVE SYNTHETIC DATA created for scaffolding and tests. None of
// it is a chemistry prediction and none of it should be read as real-world
// pricing, energetics or toxicology.
#pragma once

#include "core/osp/route.hpp"

namespace osp {

// Builds the curated synthetic world used by the CLI demo and the tests.
// Provenance strings always say "synthetic".
//
// Coverage deliberately exercised by the fixture set:
//  * three routes to target "mol-target" with different cost/energy/steps;
//  * one route with an unknown reagent cost and one with unknown step energy
//    (kept explicit, never zero-filled);
//  * one reagent with HazardStatus::Unknown and one with ScreenedCaution, so
//    the safer-reagents filter and unknown-hazard visibility are testable;
//  * two routes that tie on every objective (different ids) to test ties;
//  * one route to a different target ("mol-other-target") to test scoping;
//  * one molecule with StereoStatus::Specified, one Unspecified, one Absent
//    and one Unknown to exercise the stereo contract.
[[nodiscard]] Dataset make_synthetic_dataset();

}  // namespace osp
