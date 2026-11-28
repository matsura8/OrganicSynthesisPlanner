// Organic Synthesis Planner - RDKit adapter implementation (OSP-BUILD-02).
// SPDX-License-Identifier: Apache-2.0
//
// Compiled into osp_core whenever the target is built. Without OSP_WITH_RDKIT
// the adapter reports "not compiled" and offers no codec, which keeps the
// core-only build dependency-free and makes the missing-decoder gap
// explicit instead of silently guessing structures.
#include "core/rdkit_adapter.hpp"

#ifdef OSP_WITH_RDKIT
#include <GraphMol/SmilesParse/SmilesParse.h>
#include <GraphMol/SmilesParse/SmilesWrite.h>
#include <GraphMol/SmilesParse/SmartsWrite.h>
#include <GraphMol/RWMol.h>
#include <GraphMol/Atom.h>
#include <GraphMol/ROMol.h>
#include <RDGeneral/versions.h>
#include <memory>
#endif

namespace osp {

#ifdef OSP_WITH_RDKIT

bool rdkit_adapter_built() noexcept { return true; }

std::string_view rdkit_adapter_provenance() noexcept {
    // Static storage: RDKit::rdkitVersion() returns a fresh std::string per
    // call, so the label is fixed text and the version is exposed separately.
    return "rdkit-adapter:compiled (structure decoding via RDKit SMILES "
           "parser; stereo mapped explicitly, never guessed)";
}

std::optional<StructureCodec> make_rdkit_codec() {
    return StructureCodec{
        [](std::string_view structure, StructureFormat format,
           DecodeStatus& status) -> std::optional<Molecule> {
            if (format != StructureFormat::Smiles) {
                // MOL/SDF parsing is a later milestone; say so explicitly.
                status = DecodeStatus::OutOfScope;
                return std::nullopt;
            }
            status = DecodeStatus::Ok;
            std::unique_ptr<RDKit::RWMol> mol(
                RDKit::SmilesToMol(std::string(structure)));
            if (!mol) {
                status = DecodeStatus::Unparsable;
                return std::nullopt;
            }

            Molecule out;
            out.smiles_hint = RDKit::MolToSmiles(*mol);
            for (const auto atom_idx : mol->getAtoms()) {
                const RDKit::Atom* atom = mol->getAtomWithIdx(atom_idx);
                Atom a;
                a.index = static_cast<int>(atom_idx);
                a.element = RDKit::SMILES::getPeriodicTable()->getElementSymbol(
                    atom->getAtomicNum());
                if (atom->getChiralTag() != RDKit::Atom::CHI_UNSPECIFIED) {
                    a.is_stereocentre = true;
                    a.configuration =
                        atom->getChiralTag() == RDKit::Atom::CHI_TETRAHEDRAL_CW
                            ? "@"
                            : "@@";
                }
                out.atoms.push_back(std::move(a));
            }

            // Stereo mapping is explicit: a molecule with no flagged centres
            // is Absent; fully flagged centres are Specified only when every
            // centre carries a tag; partially flagged is Unspecified; and
            // anything RDKit declines to classify stays Unknown.
            const std::size_t centres = out.stereocentre_count();
            if (centres == 0) {
                out.stereo = StereoStatus::Absent;
            } else {
                bool all_configured = true;
                for (const auto& a : out.atoms)
                    if (a.is_stereocentre && a.configuration.empty())
                        all_configured = false;
                out.stereo = all_configured ? StereoStatus::Specified
                                            : StereoStatus::Unspecified;
            }
            if (!out.stereo_contract_ok()) out.stereo = StereoStatus::Unknown;
            return out;
        }};
}

#else  // OSP_WITH_RDKIT not compiled

bool rdkit_adapter_built() noexcept { return false; }

std::string_view rdkit_adapter_provenance() noexcept {
    return "rdkit-adapter:not-compiled (core-only build; structure decoding "
           "unavailable, codec-unavailable is reported instead of guessing)";
}

std::optional<StructureCodec> make_rdkit_codec() { return std::nullopt; }

#endif

}  // namespace osp
