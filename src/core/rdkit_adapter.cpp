// Organic Synthesis Planner - RDKit adapter implementation (OSP-APP-01).
// SPDX-License-Identifier: Apache-2.0
//
// Compiled into osp_core whenever the target is built. Without OSP_WITH_RDKIT
// the adapter reports "not compiled" and offers no codec, which keeps the
// core-only build dependency-free and makes the missing-codec gap explicit
// instead of silently guessing structures.
#include "core/rdkit_adapter.hpp"

#ifdef OSP_WITH_RDKIT
#include <GraphMol/Atom.h>
#include <GraphMol/Bond.h>
#include <GraphMol/ChemReactions/Reaction.h>
#include <GraphMol/ChemReactions/ReactionParser.h>
#include <GraphMol/FileParsers/FileParsers.h>
#include <GraphMol/MolOps.h>
#include <GraphMol/PeriodicTable.h>
#include <GraphMol/ROMol.h>
#include <GraphMol/RWMol.h>
#include <GraphMol/SmilesParse/SmilesParse.h>
#include <GraphMol/SmilesParse/SmilesWrite.h>
#include <GraphMol/Substruct/SubstructMatch.h>

#if __has_include(<GraphMol/FileParsers/MolWriters.h>)
#include <GraphMol/FileParsers/MolWriters.h>
#endif

#include <algorithm>
#include <exception>
#include <memory>
#include <set>
#include <string>
#include <vector>
#endif

#ifdef OSP_WITH_RDKIT

namespace osp {

namespace {

constexpr const char* kRdkitProvenance =
    "rdkit-adapter:compiled (validated SMILES/MOL/SDF via RDKit; stereo and "
    "mixtures mapped explicitly, never guessed)";

std::string trim_ws(std::string_view v) {
    std::size_t b = 0, e = v.size();
    while (b < e && (v[b] == ' ' || v[b] == '\t' || v[b] == '\n' ||
                     v[b] == '\r'))
        ++b;
    while (e > b && (v[e - 1] == ' ' || v[e - 1] == '\t' || v[e - 1] == '\n' ||
                     v[e - 1] == '\r'))
        --e;
    return std::string(v.substr(b, e - b));
}

// An SDF separator takes a full line. Keep the following MOL header
// intact, including an empty title line.
std::vector<std::string> split_sdf_records(std::string_view sdf) {
    std::vector<std::string> records;
    std::size_t record_start = 0;
    const auto append = [&](std::size_t end) {
        const auto record = sdf.substr(record_start, end - record_start);
        if (record.find_first_not_of(" \t\r\n") != std::string_view::npos)
            records.emplace_back(record);
    };
    for (std::size_t line_start = 0; line_start < sdf.size();) {
        const auto line_end = sdf.find('\n', line_start);
        auto line = sdf.substr(line_start, line_end - line_start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const auto next = line_end == std::string_view::npos ? sdf.size() : line_end + 1;
        if (line == "$$$$") {
            append(line_start);
            record_start = next;
        }
        line_start = next;
    }
    append(sdf.size());
    return records;
}

BondOrder map_bond_order(RDKit::Bond::BondType t) {
    switch (t) {
        case RDKit::Bond::SINGLE: return BondOrder::Single;
        case RDKit::Bond::DOUBLE: return BondOrder::Double;
        case RDKit::Bond::TRIPLE: return BondOrder::Triple;
        case RDKit::Bond::AROMATIC: return BondOrder::Aromatic;
        default: return BondOrder::Unknown;
    }
}

BondStereo map_bond_stereo(const RDKit::Bond* bond) {
    if (bond == nullptr) return BondStereo::None;
    // Double-bond E/Z (and aromatic E/Z, best effort) via BondStereo.
    const RDKit::Bond::BondStereo st = bond->getStereo();
    if (st == RDKit::Bond::STEREOE) return BondStereo::E;
    if (st == RDKit::Bond::STEREOZ) return BondStereo::Z;
    if (st == RDKit::Bond::STEREOANY) return BondStereo::Either;
    // Tetrahedral wedges via BondDir on single bonds.
    if (bond->getBondType() == RDKit::Bond::SINGLE) {
        const RDKit::Bond::BondDir dir = bond->getBondDir();
        if (dir == RDKit::Bond::BEGINWEDGE) return BondStereo::Up;
        if (dir == RDKit::Bond::BEGINDASH) return BondStereo::Down;
        if (dir == RDKit::Bond::UNKNOWN) return BondStereo::Unknown;
    } else {
        if (bond->getBondDir() == RDKit::Bond::UNKNOWN)
            return BondStereo::Unknown;
    }
    return BondStereo::None;
}

// Closed element vocabulary for the RDKit rebuild path (encoder). Returns -1
// for unsupported symbols so the encoder fails explicitly instead of guessing
// an atomic number.
int element_to_atomic_number(const std::string& element) {
    if (element == "*") return 0;
    if (element == "H") return 1;
    if (element == "B") return 5;
    if (element == "C") return 6;
    if (element == "N") return 7;
    if (element == "O") return 8;
    if (element == "F") return 9;
    if (element == "Na") return 11;
    if (element == "Mg") return 12;
    if (element == "P") return 15;
    if (element == "S") return 16;
    if (element == "Cl") return 17;
    if (element == "K") return 19;
    if (element == "Ca") return 20;
    if (element == "Br") return 35;
    if (element == "I") return 53;
    // Lowercase aromatic spellings map to their uppercase atomic numbers; the
    // aromatic flag travels separately on Atom::is_aromatic.
    if (element == "c") return 6;
    if (element == "n") return 7;
    if (element == "o") return 8;
    if (element == "s") return 16;
    return -1;
}

// Converts one sanitised RDKit molecule into the core model. `sdf_text`
// carries the original SDF when this molecule came from a multi-record SDF
// (else empty); `mol_block_in` carries the original MOL block for
// single-record MOL decodes so same-format round trips can echo it.
Molecule romol_to_molecule(const RDKit::ROMol& mol, std::string sdf_text,
                           std::string mol_block_in) {
    Molecule out;
    bool stereo_failed = false;
    try {
        // Force perception so _ChiralityPossible is populated for unspecified
        // centres (flagPossibleStereoCenters=true); failures degrade to
        // Unknown rather than throwing.
        RDKit::MolOps::assignStereochemistry(const_cast<RDKit::ROMol&>(mol),
                                             true, true, true);
    } catch (...) {
        stereo_failed = true;
    }
    const RDKit::PeriodicTable* table = RDKit::PeriodicTable::getTable();
    const unsigned int n_atoms = mol.getNumAtoms();
    out.atoms.reserve(n_atoms);
    bool any_dummy = false;
    bool any_chi_other = false;
    for (unsigned int i = 0; i < n_atoms; ++i) {
        const RDKit::Atom* atom = mol.getAtomWithIdx(i);
        Atom a;
        a.index = static_cast<int>(i);
        if (atom->getAtomicNum() == 0) {
            // Dummy/query atom: map to "*" directly so the encoder's closed
            // vocabulary round-trips it instead of failing on a table label.
            a.element = "*";
            any_dummy = true;
        } else {
            try {
                a.element = table->getElementSymbol(atom->getAtomicNum());
            } catch (...) {
                a.element = "*";
                any_dummy = true;
            }
            if (a.element.empty()) {
                a.element = "*";
                any_dummy = true;
            }
        }
        a.formal_charge = atom->getFormalCharge();
        a.is_aromatic = atom->getIsAromatic();
        const RDKit::Atom::ChiralType tag = atom->getChiralTag();
        if (tag == RDKit::Atom::CHI_TETRAHEDRAL_CW) {
            a.is_stereocentre = true;
            a.configuration = "@";
        } else if (tag == RDKit::Atom::CHI_TETRAHEDRAL_CCW) {
            a.is_stereocentre = true;
            a.configuration = "@@";
        } else if (tag == RDKit::Atom::CHI_OTHER) {
            a.is_stereocentre = true;
            any_chi_other = true;
        } else if (atom->hasProp("_ChiralityPossible")) {
            a.is_stereocentre = true;
        }
        out.atoms.push_back(std::move(a));
    }
    const unsigned int n_bonds = mol.getNumBonds();
    out.bonds.reserve(n_bonds);
    for (unsigned int i = 0; i < n_bonds; ++i) {
        const RDKit::Bond* bond = mol.getBondWithIdx(i);
        Bond b;
        b.begin = static_cast<int>(bond->getBeginAtomIdx());
        b.end = static_cast<int>(bond->getEndAtomIdx());
        b.order = map_bond_order(bond->getBondType());
        b.stereo = map_bond_stereo(bond);
        out.bonds.push_back(b);
    }
    // Mixture state from disconnected fragments.
    try {
        std::vector<std::vector<int>> frags;
        RDKit::MolOps::getMolFrags(mol, frags);
        out.mixture_known = true;
        out.fragment_count = frags.empty() ? 1 : frags.size();
        out.is_mixture = out.fragment_count > 1;
        std::vector<std::string> per_frag;
        per_frag.reserve(frags.size());
        for (const auto& frag : frags) {
            try {
                per_frag.push_back(RDKit::MolFragmentToSmiles(mol, frag));
            } catch (...) {
                per_frag.clear();
                break;
            }
        }
        if (per_frag.size() == frags.size()) out.fragment_smiles = per_frag;
    } catch (...) {
        out.mixture_known = false;
        out.is_mixture = false;
        out.fragment_count = 0;
    }
    if (stereo_failed || any_dummy || any_chi_other) {
        out.stereo = StereoStatus::Unknown;
    } else {
        out.stereo = infer_stereo_status(out);
        for (const auto& b : out.bonds) {
            if (b.stereo == BondStereo::Unknown) {
                out.stereo = StereoStatus::Unknown;
                break;
            }
        }
    }
    if (out.stereo != StereoStatus::Unknown && !out.stereo_contract_ok())
        out.stereo = StereoStatus::Unknown;
    try {
        out.canonical_smiles = RDKit::MolToSmiles(mol, true);
    } catch (...) {
    }
    if (!mol_block_in.empty()) {
        out.mol_block = std::move(mol_block_in);
    } else {
        try {
            out.mol_block = RDKit::MolToMolBlock(mol);
        } catch (...) {
        }
    }
    out.sdf_text = std::move(sdf_text);
    out.smiles_hint = out.canonical_smiles;
    out.codec_provenance = kRdkitProvenance;
    return out;
}

// Parses one MOL block with the RDKit v2 FileParsers API
// (RDKit::v2::FileParsers::MolFromMolBlock; the legacy RDKit::MolFromMolBlock
// free function was removed in current RDKit releases). Returns nullptr on
// failure so callers keep the explicit Unparsable path; exceptions propagate
// to the rdkit_decode catch blocks.
std::unique_ptr<RDKit::RWMol> mol_from_molblock(const std::string& block) {
    return RDKit::v2::FileParsers::MolFromMolBlock(block);
}

// Combines several SDF records (each already parsed) into one mixture
// molecule with concatenated atoms/bonds and summed fragment counts.
Molecule romols_to_mixture(
    const std::vector<std::unique_ptr<RDKit::RWMol>>& mols,
    std::string sdf_text) {
    Molecule out;
    bool any_unknown = false;
    std::size_t total_frags = 0;
    std::vector<std::string> per_frag_all;
    std::vector<std::string> per_record_smiles;
    int offset = 0;
    for (const auto& mol_ptr : mols) {
        const RDKit::ROMol& mol = *mol_ptr;
        Molecule part = romol_to_molecule(mol, {}, {});
        if (part.stereo == StereoStatus::Unknown) any_unknown = true;
        const int part_size = static_cast<int>(part.atoms.size());
        for (auto& a : part.atoms) {
            a.index += offset;
            out.atoms.push_back(std::move(a));
        }
        for (auto& b : part.bonds) {
            b.begin += offset;
            b.end += offset;
            out.bonds.push_back(std::move(b));
        }
        offset += part_size;
        total_frags += part.mixture_known ? part.fragment_count : 0;
        for (auto& s : part.fragment_smiles) per_frag_all.push_back(std::move(s));
        if (!part.canonical_smiles.empty())
            per_record_smiles.push_back(part.canonical_smiles);
    }
    out.mixture_known = true;
    out.fragment_count = total_frags == 0 ? mols.size() : total_frags;
    out.is_mixture = out.fragment_count > 1;
    if (per_frag_all.size() == out.fragment_count)
        out.fragment_smiles = std::move(per_frag_all);
    out.stereo = any_unknown ? StereoStatus::Unknown
                             : infer_stereo_status(out);
    if (out.stereo != StereoStatus::Unknown) {
        for (const auto& b : out.bonds) {
            if (b.stereo == BondStereo::Unknown) {
                out.stereo = StereoStatus::Unknown;
                break;
            }
        }
    }
    if (out.stereo != StereoStatus::Unknown && !out.stereo_contract_ok())
        out.stereo = StereoStatus::Unknown;
    std::string joined;
    for (std::size_t i = 0; i < per_record_smiles.size(); ++i) {
        if (i > 0) joined += ".";
        joined += per_record_smiles[i];
    }
    out.canonical_smiles = std::move(joined);
    out.smiles_hint = out.canonical_smiles;
    out.sdf_text = std::move(sdf_text);
    out.codec_provenance = kRdkitProvenance;
    return out;
}

std::optional<Molecule> rdkit_decode(std::string_view structure,
                                     StructureFormat format,
                                     DecodeStatus& status) {
    if (structure.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        status = DecodeStatus::Unparsable;
        return std::nullopt;
    }
    try {
        if (format == StructureFormat::Smiles) {
            auto mol =
                RDKit::v2::SmilesParse::MolFromSmiles(trim_ws(structure));
            if (!mol) {
                status = DecodeStatus::Unparsable;
                return std::nullopt;
            }
            status = DecodeStatus::Ok;
            return romol_to_molecule(*mol, {}, {});
        }
        const std::string text(structure);
        if (format == StructureFormat::Mol) {
            std::unique_ptr<RDKit::RWMol> mol = mol_from_molblock(text);
            if (!mol) {
                status = DecodeStatus::Unparsable;
                return std::nullopt;
            }
            status = DecodeStatus::Ok;
            return romol_to_molecule(*mol, {}, text);
        }
        // SDF: one or more MOL records separated by "$$$$".
        const std::vector<std::string> records = split_sdf_records(text);
        if (records.empty()) {
            status = DecodeStatus::Unparsable;
            return std::nullopt;
        }
        std::vector<std::unique_ptr<RDKit::RWMol>> mols;
        mols.reserve(records.size());
        for (const auto& rec : records) {
            std::unique_ptr<RDKit::RWMol> mol = mol_from_molblock(rec);
            if (!mol) {
                status = DecodeStatus::Unparsable;
                return std::nullopt;
            }
            mols.push_back(std::move(mol));
        }
        status = DecodeStatus::Ok;
        if (mols.size() == 1)
            return romol_to_molecule(*mols.front(), text, {});
        return romols_to_mixture(mols, text);
    } catch (const std::exception&) {
        status = DecodeStatus::Unparsable;
        return std::nullopt;
    } catch (...) {
        status = DecodeStatus::Unparsable;
        return std::nullopt;
    }
}

std::optional<std::string> rdkit_encode(const Molecule& m,
                                        StructureFormat format,
                                        std::string& detail) {
    if (m.atoms.empty()) {
        detail = "rdkit encoder: empty molecule (no atoms) cannot be encoded";
        return std::nullopt;
    }
    // Indices must be dense 0..n-1 for the rebuild.
    {
        std::vector<int> ids;
        ids.reserve(m.atoms.size());
        for (const auto& a : m.atoms) ids.push_back(a.index);
        std::sort(ids.begin(), ids.end());
        for (std::size_t i = 0; i < ids.size(); ++i) {
            if (ids[i] != static_cast<int>(i)) {
                detail =
                    "rdkit encoder: atom indices must be dense 0..n-1 "
                    "(re-add atoms via the drawing workflow)";
                return std::nullopt;
            }
        }
    }
    for (const auto& b : m.bonds) {
        if (b.order == BondOrder::Unknown) {
            detail =
                "rdkit encoder: bond with unknown order cannot be encoded "
                "(set single/double/triple/aromatic explicitly)";
            return std::nullopt;
        }
    }
    try {
        RDKit::RWMol mol;
        // Atoms in index order.
        std::vector<const Atom*> ordered;
        ordered.reserve(m.atoms.size());
        for (const auto& a : m.atoms) ordered.push_back(&a);
        std::sort(ordered.begin(), ordered.end(),
                  [](const Atom* a, const Atom* b) { return a->index < b->index; });
        for (const Atom* a : ordered) {
            const int num = element_to_atomic_number(a->element);
            if (num < 0) {
                detail = "rdkit encoder: unsupported element '" + a->element +
                         "' (closed vocabulary: H B C N O F Na Mg P S Cl K Ca "
                         "Br I plus '*' dummy)";
                return std::nullopt;
            }
            auto* ratom = new RDKit::Atom(num);
            ratom->setFormalCharge(a->formal_charge);
            ratom->setIsAromatic(a->is_aromatic);
            if (a->is_stereocentre) {
                if (a->configuration == "@")
                    ratom->setChiralTag(RDKit::Atom::CHI_TETRAHEDRAL_CW);
                else if (a->configuration == "@@")
                    ratom->setChiralTag(RDKit::Atom::CHI_TETRAHEDRAL_CCW);
            }
            mol.addAtom(ratom, true, true);
        }
        auto is_centre = [&](int idx) {
            for (const auto& a : m.atoms)
                if (a.index == idx) return a.is_stereocentre;
            return false;
        };
        for (const auto& b : m.bonds) {
            RDKit::Bond::BondType bt = RDKit::Bond::SINGLE;
            switch (b.order) {
                case BondOrder::Single: bt = RDKit::Bond::SINGLE; break;
                case BondOrder::Double: bt = RDKit::Bond::DOUBLE; break;
                case BondOrder::Triple: bt = RDKit::Bond::TRIPLE; break;
                case BondOrder::Aromatic: bt = RDKit::Bond::AROMATIC; break;
                case BondOrder::Unknown: bt = RDKit::Bond::SINGLE; break;
            }
            const int got = mol.addBond(static_cast<unsigned int>(b.begin),
                                        static_cast<unsigned int>(b.end), bt);
            if (got < 0) {
                detail = "rdkit encoder: RDKit rejected bond " +
                         std::to_string(b.begin) + "-" + std::to_string(b.end);
                return std::nullopt;
            }
            RDKit::Bond* rb = mol.getBondBetweenAtoms(
                static_cast<unsigned int>(b.begin),
                static_cast<unsigned int>(b.end));
            if (rb == nullptr) continue;
            switch (b.stereo) {
                case BondStereo::None: break;
                case BondStereo::Up:
                    rb->setBondDir(is_centre(b.end) && !is_centre(b.begin)
                                       ? RDKit::Bond::ENDUPRIGHT
                                       : RDKit::Bond::BEGINWEDGE);
                    break;
                case BondStereo::Down:
                    rb->setBondDir(is_centre(b.end) && !is_centre(b.begin)
                                       ? RDKit::Bond::ENDDOWNRIGHT
                                       : RDKit::Bond::BEGINDASH);
                    break;
                case BondStereo::E:
                case BondStereo::Z:
                    break;  // Assign after RDKit has sanitized the full graph.
                case BondStereo::Either:
                    if (b.order == BondOrder::Double ||
                        b.order == BondOrder::Aromatic)
                        rb->setStereo(RDKit::Bond::STEREOANY);
                    break;
                case BondStereo::Unknown:
                    rb->setBondDir(RDKit::Bond::UNKNOWN);
                    break;
            }
        }
        try {
            RDKit::MolOps::sanitizeMol(mol);
        } catch (const std::exception& e) {
            detail = std::string("rdkit encoder: sanitisation failed (") +
                     e.what() + ")";
            return std::nullopt;
        }
        try {
            RDKit::MolOps::assignStereochemistry(mol, true, true);
        } catch (...) {
        }
        const auto is_ez = [](const Bond& b) {
            return b.stereo == BondStereo::E || b.stereo == BondStereo::Z;
        };
        if (std::any_of(m.bonds.begin(), m.bonds.end(), is_ez)) {
            // Determine the two ranked substituents on a copy. Stereo
            // discovery marks potential bonds as unspecified.
            RDKit::RWMol candidates(mol);
            RDKit::MolOps::findPotentialStereoBonds(candidates);
            for (const auto& b : m.bonds) {
                if (!is_ez(b)) continue;
                auto* bond = mol.getBondBetweenAtoms(
                    static_cast<unsigned int>(b.begin), static_cast<unsigned int>(b.end));
                const auto& neighbors =
                    candidates.getBondWithIdx(bond->getIdx())->getStereoAtoms();
                if (neighbors.size() != 2) {
                    detail = "rdkit encoder: cannot represent E/Z on bond " +
                             std::to_string(b.begin) + "-" + std::to_string(b.end);
                    return std::nullopt;
                }
                bond->setStereoAtoms(static_cast<unsigned int>(neighbors[0]),
                                     static_cast<unsigned int>(neighbors[1]));
                bond->setStereo(b.stereo == BondStereo::E ? RDKit::Bond::STEREOE
                                                          : RDKit::Bond::STEREOZ);
            }
            RDKit::MolOps::setDoubleBondNeighborDirections(mol);
        }
        if (format == StructureFormat::Smiles) {
            detail = "rdkit smiles encode (isomeric)";
            return RDKit::MolToSmiles(mol, true);
        }
        if (format == StructureFormat::Mol) {
            detail = "rdkit mol encode";
            return RDKit::MolToMolBlock(mol);
        }
        detail = "rdkit sdf encode (single record)";
        return RDKit::MolToMolBlock(mol) + "$$$$\n";
    } catch (const std::exception& e) {
        detail =
            std::string("rdkit encoder failed (") + e.what() + ")";
        return std::nullopt;
    } catch (...) {
        detail = "rdkit encoder failed (unknown exception)";
        return std::nullopt;
    }
}

}  // namespace

bool rdkit_adapter_built() noexcept { return true; }

namespace {
std::unique_ptr<RDKit::RWMol> parse_without_maps(std::string_view smiles) {
    std::unique_ptr<RDKit::RWMol> mol;
    try {
        mol.reset(RDKit::SmilesToMol(std::string(smiles)));
    } catch (const std::exception&) {
        mol.reset();
    }
    if (mol)
        for (auto* a : mol->atoms()) a->setAtomMapNum(0);
    return mol;
}
}  // namespace

std::optional<std::string> rdkit_canonical_smiles(std::string_view smiles) {
    auto mol = parse_without_maps(smiles);
    if (!mol) return std::nullopt;
    try {
        return RDKit::MolToSmiles(*mol);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<std::vector<int>> rdkit_substructure_counts(std::string_view smiles,
                                                          const std::vector<std::string>& smarts) {
    auto mol = parse_without_maps(smiles);
    if (!mol) return std::nullopt;
    std::vector<int> counts;
    counts.reserve(smarts.size());
    for (const auto& s : smarts) {
        std::unique_ptr<RDKit::RWMol> pattern;
        try {
            pattern.reset(RDKit::SmartsToMol(s));
        } catch (const std::exception&) {
            pattern.reset();
        }
        if (!pattern) {
            counts.push_back(-1);
            continue;
        }
        RDKit::SubstructMatchParameters params;
        params.maxMatches = 64;
        counts.push_back(static_cast<int>(RDKit::SubstructMatch(*mol, *pattern, params).size()));
    }
    return counts;
}

std::optional<std::vector<std::vector<std::string>>> rdkit_run_reaction(
    std::string_view smiles, std::string_view reaction_smarts, std::size_t max_outcomes) {
    auto mol = parse_without_maps(smiles);
    if (!mol) return std::nullopt;
    std::unique_ptr<RDKit::ChemicalReaction> rxn;
    try {
        rxn = RDKit::v2::ReactionParser::ReactionFromSmarts(std::string(reaction_smarts));
        if (!rxn || rxn->getNumReactantTemplates() != 1) return std::nullopt;
        rxn->initReactantMatchers(true);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    std::vector<RDKit::MOL_SPTR_VECT> products;
    try {
        RDKit::MOL_SPTR_VECT in{RDKit::ROMOL_SPTR(new RDKit::ROMol(*mol))};
        products = rxn->runReactants(in, 200);
    } catch (const std::exception&) {
        return std::vector<std::vector<std::string>>{};
    }
    std::vector<std::vector<std::string>> out;
    std::set<std::vector<std::string>> seen;
    for (const auto& outcome : products) {
        std::vector<std::string> smis;
        bool ok = !outcome.empty();
        for (const auto& p : outcome) {
            try {
                RDKit::RWMol rw(*p);
                // Atoms the template touched get their hydrogens recomputed:
                // a bracket atom such as [C@H] keeps a fixed explicit H count
                // otherwise and fails sanitization once its bonds change.
                for (auto* a : rw.atoms())
                    if (a->hasProp("old_mapno") && !a->getIsAromatic()) {
                        a->setNumExplicitHs(0);
                        a->setNoImplicit(false);
                    }
                RDKit::MolOps::sanitizeMol(rw);
                // Round-trip through SMILES so the string matches what the
                // database builder wrote for the same molecule.
                const auto canon = rdkit_canonical_smiles(RDKit::MolToSmiles(rw));
                if (!canon || canon->empty()) {
                    ok = false;
                    break;
                }
                smis.push_back(*canon);
            } catch (const std::exception&) {
                ok = false;
                break;
            }
        }
        if (!ok) continue;
        std::sort(smis.begin(), smis.end());
        if (!seen.insert(smis).second) continue;
        out.push_back(std::move(smis));
        if (out.size() >= max_outcomes) break;
    }
    return out;
}

std::string_view rdkit_adapter_provenance() noexcept {
    return kRdkitProvenance;
}

std::optional<StructureCodec> make_rdkit_codec() {
    return StructureCodec{[](std::string_view structure, StructureFormat format,
                             DecodeStatus& status) -> std::optional<Molecule> {
        return rdkit_decode(structure, format, status);
    }};
}

std::optional<StructureEncoder> make_rdkit_encoder() {
    return StructureEncoder{[](const Molecule& m, StructureFormat format,
                               std::string& detail) -> std::optional<std::string> {
        return rdkit_encode(m, format, detail);
    }};
}

std::optional<CodecSet> make_rdkit_codec_set() {
    CodecSet set;
    set.decode = *make_rdkit_codec();
    set.encode = *make_rdkit_encoder();
    set.provenance = std::string(kRdkitProvenance);
    return set;
}

}  // namespace osp

#else  // OSP_WITH_RDKIT not compiled

namespace osp {

bool rdkit_adapter_built() noexcept { return false; }

std::optional<std::string> rdkit_canonical_smiles(std::string_view) { return std::nullopt; }

std::optional<std::vector<int>> rdkit_substructure_counts(std::string_view,
                                                          const std::vector<std::string>&) {
    return std::nullopt;
}

std::optional<std::vector<std::vector<std::string>>> rdkit_run_reaction(std::string_view,
                                                                        std::string_view,
                                                                        std::size_t) {
    return std::nullopt;
}

std::string_view rdkit_adapter_provenance() noexcept {
    return "rdkit-adapter:not-compiled (core-only build; structure decoding "
           "unavailable, codec-unavailable is reported instead of guessing)";
}

std::optional<StructureCodec> make_rdkit_codec() { return std::nullopt; }
std::optional<StructureEncoder> make_rdkit_encoder() { return std::nullopt; }
std::optional<CodecSet> make_rdkit_codec_set() { return std::nullopt; }

}  // namespace osp

#endif
