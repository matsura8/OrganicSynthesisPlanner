// Organic Synthesis Planner - OSP-ENGINE-06 research engines: parameter
// schemas and validation, presets (JSON), tblite command lines and output
// parsing, PySCF job documents and result parsing, inputs, WSL paths, and
// live runs when tblite (next to xtb / OSP_TBLITE) or PySCF
// (OSP_PYSCF_PYTHON) is installed.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "core/osp/json_lite.hpp"
#include "core/osp/workbench.hpp"
#include "engines/osp/research_engines.hpp"
#include "engines/osp/xtb_runner.hpp"

using namespace osp;

namespace {

const char* kWater =
    "3\nwater\nO 0.000 0.000 0.117\nH 0.000 0.757 -0.469\nH 0.000 -0.757 -0.469\n";

bool has_issue(const std::vector<std::string>& v, const std::string& part) {
    return std::any_of(v.begin(), v.end(),
                       [&](const std::string& s) { return s.find(part) != std::string::npos; });
}

bool has_arg(const std::vector<std::string>& a, const std::string& x) {
    return std::find(a.begin(), a.end(), x) != a.end();
}

}  // namespace

TEST_CASE(research_schema_defaults_are_valid) {
    for (const auto* info : {&pyscf_engine_info(), &tblite_engine_info()}) {
        CHECK(validate_params(*info, {}).empty());
        CHECK(validate_params(*info, default_params(*info)).empty());
        for (const auto& p : info->params) {
            CHECK(!p.key.empty() && !p.label.empty() && !p.group.empty() && !p.help.empty());
            if (p.type == ParamType::Choice)
                CHECK(std::find(p.choices.begin(), p.choices.end(), p.default_value) != p.choices.end());
        }
    }
    CHECK(research_engine_info("pyscf") == &pyscf_engine_info());
    CHECK(research_engine_info("orca") == nullptr);
    CHECK(find_param(pyscf_engine_info(), "xc") != nullptr);
    CHECK_EQ(complete_params(pyscf_engine_info(), {{"basis", "cc-pVTZ"}}).at("xc"), std::string("B3LYP"));
}

TEST_CASE(research_validation_rejects_bad_values) {
    const auto& py = pyscf_engine_info();
    CHECK(has_issue(validate_params(py, {{"nonsense", "1"}}), "unknown parameter"));
    CHECK(has_issue(validate_params(py, {{"method", "DFTB"}}), "not one of the allowed"));
    CHECK(has_issue(validate_params(py, {{"grid_level", "12"}}), "integer from 0 to 9"));
    CHECK(has_issue(validate_params(py, {{"conv_tol", "abc"}}), "must be a number"));
    CHECK(has_issue(validate_params(py, {{"newton", "maybe"}}), "true or false"));
    CHECK(has_issue(validate_params(py, {{"xc", "B3LYP; import os"}}), "characters that are not allowed"));
    CHECK(has_issue(validate_params(py, {{"basis", ""}}), "a value is required"));
    CHECK(validate_params(py, {{"xc", "0.25*HF + 0.75*PBE, PBE"}}).empty());
    CHECK(has_issue(validate_params(py, {{"task", "optimize"}, {"method", "CCSD(T)"}}), "HF, DFT and MP2"));
    CHECK(has_issue(validate_params(py, {{"solvent_model", "SMD"}, {"solvent", "custom"}, {"solvent_eps", "5"}}),
                    "SMD needs a named solvent"));
    CHECK(has_issue(validate_params(py, {{"solvent_model", "C-PCM"}, {"solvent", "custom"}}), "dielectric"));
    CHECK(validate_params(py, {{"solvent_model", "C-PCM"}, {"solvent", "custom"}, {"solvent_eps", "12.5"}}).empty());
    CHECK(validate_params(py, {{"basis_overrides", "O=aug-cc-pVDZ,H=cc-pVDZ"}}).empty());
    CHECK(has_issue(validate_params(py, {{"basis_overrides", "Xx=sto-3g"}}), "not Element=basis"));

    const auto& tb = tblite_engine_info();
    CHECK(has_issue(validate_params(tb, {{"solvation", "alpb"}, {"solvent", "custom"}, {"solvent_eps", "9"}}),
                    "named (parametrized) solvent"));
    CHECK(validate_params(tb, {{"solvation", "cpcm"}, {"solvent", "custom"}, {"solvent_eps", "9"}}).empty());
    CHECK(has_issue(validate_params(tb, {{"born_kernel", "p16"}}), "only used with"));
    CHECK(has_issue(validate_params(tb, {{"efield", "1,2"}}), "three numbers"));
    CHECK(validate_params(tb, {{"efield", "0,0,0.5"}}).empty());
    CHECK(has_issue(validate_params(tb, {{"param_file", "/no/such/params.toml"}}), "file not found"));
}

TEST_CASE(research_params_json_and_assignments) {
    const ParamSet p = {{"method", "MP2"}, {"basis", "cc-pVTZ"}, {"density_fit", "true"}};
    std::string err;
    const auto back = params_from_json(params_to_json(p), err);
    CHECK(back.has_value());
    CHECK(*back == p);
    const auto mixed = params_from_json("{\"grid_level\": 5, \"newton\": true, \"xc\": \"PBE0\"}", err);
    CHECK(mixed.has_value());
    CHECK_EQ(mixed->at("grid_level"), std::string("5"));
    CHECK_EQ(mixed->at("newton"), std::string("true"));
    CHECK(!params_from_json("[1,2]", err).has_value());
    CHECK(!params_from_json("{\"a\": [1]}", err).has_value());
    const auto kv = parse_param_assignments({"xc=PBE0", "basis=def2-TZVP"}, err);
    CHECK(kv.has_value());
    CHECK_EQ(kv->at("basis"), std::string("def2-TZVP"));
    CHECK(!parse_param_assignments({"novalue"}, err).has_value());
    CHECK_EQ(describe_params(pyscf_engine_info(), {}), std::string("defaults"));
    CHECK_EQ(describe_params(pyscf_engine_info(), {{"xc", "PBE0"}, {"basis", "def2-SVP"}}),
             std::string("xc=PBE0"));
}

TEST_CASE(research_input_validation) {
    ResearchInput in{kWater, 0, 1, "water"};
    CHECK(validate_research_input(in).empty());
    in.multiplicity = 2;
    CHECK(has_issue(validate_research_input(in), "impossible with 10 electrons"));
    in.charge = 1;  // water cation: doublet
    CHECK(validate_research_input(in).empty());
    ResearchInput bad{"2\nx\nO 0 0 0\n", 0, 1, ""};
    CHECK(has_issue(validate_research_input(bad), "declares 2 atoms"));
    ResearchInput el{"1\nx\nQq 0 0 0\n", 0, 1, ""};
    CHECK(has_issue(validate_research_input(el), "unknown element"));
    ResearchInput big{"600\nx\n", 0, 1, ""};
    CHECK(has_issue(validate_research_input(big), "atom count"));
    CHECK_EQ(to_wsl_path("C:\\work\\job.json"), std::string("/mnt/c/work/job.json"));
    CHECK_EQ(to_wsl_path("/home/me/x"), std::string("/home/me/x"));

    // A workbench molecule: explicit hydrogens, force-field coordinates.
    const auto entries = make_synthetic_workbench_entries();
    CHECK(!entries.empty());
    std::string err;
    bool made_any = false;
    for (const auto& e : entries) {
        const auto r = research_input_from_molecule(e.molecule, "", err);
        if (!r) continue;
        made_any = true;
        CHECK(validate_research_input(*r).empty());
        CHECK(r->xyz.find('H') != std::string::npos);
        // A geometry with the wrong atom count is refused.
        CHECK(!research_input_from_molecule(e.molecule, "1\nx\nH 0 0 0\n", err).has_value());
        break;
    }
    CHECK(made_any);
}

TEST_CASE(research_tblite_arguments) {
    const ResearchInput in{kWater, -1, 2, "w"};
    const ParamSet c = complete_params(tblite_engine_info(),
                                       {{"method", "gfn1"}, {"solvation", "alpb"}, {"solvent", "dmso"},
                                        {"born_kernel", "still"}, {"mixer_damping", "0.2"},
                                        {"etemp", "1000"}, {"spin_polarized", "true"}});
    const auto a = tblite_arguments(c, in, "input.xyz", "run.json", false);
    CHECK_EQ(a.front(), std::string("run"));
    CHECK_EQ(a.back(), std::string("input.xyz"));
    CHECK(has_arg(a, "gfn1") && has_arg(a, "--alpb") && has_arg(a, "dmso"));
    CHECK(has_arg(a, "--born-kernel") && has_arg(a, "still"));
    CHECK(has_arg(a, "damping=0.2") && has_arg(a, "--spin-polarized"));
    CHECK(has_arg(a, "-1") && has_arg(a, "1000"));  // charge, etemp
    const auto gas = tblite_arguments(c, in, "input.xyz", "gas.json", true);
    CHECK(!has_arg(gas, "--alpb") && !has_arg(gas, "--born-kernel"));
    const ParamSet custom = complete_params(tblite_engine_info(),
                                            {{"solvation", "cpcm"}, {"solvent", "custom"}, {"solvent_eps", "20"}});
    const auto ca = tblite_arguments(custom, in, "i.xyz", "r.json", false);
    CHECK(has_arg(ca, "--cpcm") && has_arg(ca, "20"));
}

TEST_CASE(research_tblite_output_parsing) {
    const std::string log =
        "------------------------------------------------------------\n"
        "  cycle        total energy    energy error   density error\n"
        "------------------------------------------------------------\n"
        "      1     -5.058040172185  -5.0947667E+00   2.4629119E-01\n"
        "      8     -5.078836202820  -7.7478512E-09   3.7493726E-06\n"
        "------------------------------------------------------------\n"
        "total energy             -5.0788362028205E+00 Eh\n";
    const std::string json = "{\"version\": \"0.8.0\", \"energy\": -5.0788362028204750E+00}";
    const auto r = parse_tblite_output(json, log, 0);
    CHECK(r.ok && r.converged);
    CHECK(std::fabs(*r.energy_eh + 5.0788362028) < 1e-9);
    CHECK_EQ(*r.scf_cycles, 8);
    CHECK_EQ(r.program_version, std::string("0.8.0"));
    const auto d = parse_tblite_output("", "ddX solvation support is not available in this build\nERROR STOP\n", 1);
    CHECK(d.detail.find("no ddX support") != std::string::npos);
    const auto f = parse_tblite_output("", "[Error] SCF not converged in 3 cycles\n", 1);
    CHECK(!f.ok);
    CHECK(f.detail.find("SCF not converged") != std::string::npos);
}

TEST_CASE(research_pyscf_job_and_result_parsing) {
    const ResearchInput in{kWater, 0, 1, "water"};
    const ParamSet c = complete_params(pyscf_engine_info(), {{"solvent_model", "IEF-PCM"}, {"solvent", "methanol"}});
    const auto job = parse_json(pyscf_job_json(in, c));
    CHECK(job.has_value());
    CHECK_EQ(job->str("xyz"), std::string(kWater));
    const JsonValue* params = job->get("params");
    CHECK(params != nullptr);
    CHECK_EQ(params->str("solvent_eps"), std::string("32.61"));  // filled from the solvent table
    CHECK_EQ(params->str("method"), std::string("DFT"));

    const std::string ok_json =
        "{\"ok\": true, \"energy\": -76.2861445786, \"converged\": true, \"scf_cycles\": 7, "
        "\"nao\": 24, \"homo_ev\": -8.32, \"lumo_ev\": 2.26, \"dipole_debye\": 2.31, "
        "\"mulliken\": [-0.6, 0.3, 0.3], \"opt_steps\": 4, \"optimised_xyz\": \"3\\nopt\\n\", "
        "\"versions\": {\"pyscf\": \"2.15.1\"}, \"wall_seconds\": 4.4}";
    const auto r = parse_pyscf_output(ok_json, "", 0);
    CHECK(r.ok && r.converged);
    CHECK_EQ(*r.scf_cycles, 7);
    CHECK_EQ(*r.basis_functions, 24);
    CHECK_EQ(*r.opt_steps, 4);
    CHECK_EQ(r.charges.size(), 3u);
    CHECK_EQ(r.program_version, std::string("2.15.1"));
    CHECK(format_research_result(r).find("HOMO / LUMO") != std::string::npos);
    const auto f = parse_pyscf_output("{\"ok\": false, \"error\": \"KeyError: 'xx'\"}", "", 3);
    CHECK(!f.ok);
    CHECK_EQ(f.detail, std::string("KeyError: 'xx'"));
    CHECK(!parse_pyscf_output("", "Traceback...", 1).ok);
}

TEST_CASE(research_live_tblite_when_installed) {
    ResearchRunOptions o;
    o.program = locate_tblite({}, locate_xtb().value_or("")).value_or("");
    if (o.program.empty()) return;  // tblite not installed here
    bool ok = false;
    const std::string probe = probe_tblite(o, &ok);
    CHECK(probe.find("tblite version") != std::string::npos);
    CHECK(ok);
    const bool ddx = probe.find("without ddX") == std::string::npos;
    const ResearchInput in{kWater, 0, 1, "water"};
    const auto gas = run_tblite(in, {}, o);
    CHECK(gas.ok);
    CHECK(gas.energy_eh && *gas.energy_eh < -5.0 && *gas.energy_eh > -5.2);
    const auto solv = run_tblite(in, {{"solvation", "alpb"}, {"solvent", "water"}}, o);
    CHECK(solv.ok);
    CHECK(solv.solvation_kj.has_value());
    CHECK(*solv.solvation_kj < 0.0);  // water is stabilised in water
    const auto gbe = run_tblite(in, {{"solvation", "gbe"}, {"solvent", "custom"}, {"solvent_eps", "20"}}, o);
    CHECK(gbe.ok);
    CHECK(gbe.solvation_kj && *gbe.solvation_kj < 0.0);
    const auto cpcm = run_tblite(in, {{"solvation", "cpcm"}, {"solvent", "custom"}, {"solvent_eps", "20"}}, o);
    if (ddx) {
        CHECK(cpcm.ok);
    } else {
        CHECK(!cpcm.ok);
        CHECK(cpcm.detail.find("no ddX support") != std::string::npos);
    }
}

TEST_CASE(research_live_pyscf_when_installed) {
    ResearchRunOptions o;
    o.program = locate_pyscf_python().value_or("");
    o.runner_script = locate_pyscf_runner({OSP_PYSCF_RUNNER_SOURCE}).value_or("");
    bool ok = false;
    if (o.program.empty() || o.runner_script.empty()) return;
    (void)probe_pyscf(o, &ok);
    if (!ok) return;  // this Python has no PySCF
    const ResearchInput in{kWater, 0, 1, "water"};
    const auto hf = run_pyscf(in, {{"method", "HF"}, {"basis", "sto-3g"}, {"threads", "2"}}, o);
    CHECK(hf.ok);
    CHECK(hf.energy_eh && std::fabs(*hf.energy_eh + 74.96) < 0.05);
    const auto bad = run_pyscf(in, {{"method", "HF"}, {"basis", "sto-3g"}, {"max_cycle", "1"},
                                    {"init_guess", "1e"}}, o);
    CHECK(!bad.ok);
}
