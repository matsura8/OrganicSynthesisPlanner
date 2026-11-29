// Organic Synthesis Planner - Qt 6 molecule workbench (OSP-APP-04).
// SPDX-License-Identifier: Apache-2.0
//
// Configure-optional: built only when OSP_BUILD_GUI=ON and a local Qt 6 is
// found. Shows synthetic fixture routes, the approved bounded route search
// + comparison (all four objectives, batch heat/energy, inventory price
// provenance, explicit abstentions) plus the full molecule workbench:
// structure editor (SMILES/MOL/SDF), validated round trips, schematic drawing
// canvas, manual atom/bond editing and cache-first CAS lookup with explicit
// cached/source choice and provenance. All values are synthetic fixtures,
// cache records or codec results over user-supplied structures; offline and
// CPU-only (transports disabled, no network).
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QTextEdit>
#include <QVBoxLayout>
#include <QWidget>

#include <QPainter>
#include <QPaintEvent>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/osp/cas_cache.hpp"
#include "core/osp/cas_fixtures.hpp"
#include "core/osp/cas_resolver.hpp"
#include "core/osp/fixtures.hpp"
#include "core/osp/ranking.hpp"
#include "core/osp/route_compare.hpp"
#include "core/osp/workbench.hpp"
#include "core/rdkit_adapter.hpp"

namespace {

QString money(const osp::TriValue<double>& v) {
    if (!v.known()) return QStringLiteral("<unknown>");
    return QString::number(*v.value, 'f', 2) + QStringLiteral(" USD");
}
QString energy(const osp::TriValue<double>& v) {
    if (!v.known()) return QStringLiteral("<unknown>");
    return QString::number(*v.value, 'f', 1) + QStringLiteral(" kJ/mol");
}

QString qstr(std::string_view v) {
    return QString::fromUtf8(v.data(), static_cast<int>(v.size()));
}

// Schematic drawing canvas (no Qt signals/slots, so no MOC needed). Paints
// atoms at compute_layout() positions with bonds, wedges and charges. This is
// a connectivity schematic, not a chemical 2D depiction.
class MoleculeCanvas : public QWidget {
  public:
    explicit MoleculeCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(280, 180);
    }
    void set_molecule(const osp::Molecule& m) {
        mol_ = m;
        update();
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), Qt::white);
        if (mol_.atoms.empty()) {
            p.drawText(rect(), Qt::AlignCenter,
                       QStringLiteral("no atoms (add via drawing controls)"));
            return;
        }
        const std::vector<osp::Vec2> layout = osp::compute_layout(mol_);
        if (layout.size() != mol_.atoms.size()) {
            p.drawText(rect(), Qt::AlignCenter,
                       QStringLiteral("layout unavailable"));
            return;
        }
        double max_x = 0.0, max_y = 0.0;
        for (const auto& v : layout) {
            if (v.x > max_x) max_x = v.x;
            if (v.y > max_y) max_y = v.y;
        }
        const double pad = 30.0;
        const double w = static_cast<double>(width()) - 2.0 * pad;
        const double h = static_cast<double>(height()) - 2.0 * pad;
        const double sx = max_x > 0.0 ? w / max_x : 1.0;
        const double sy = max_y > 0.0 ? h / max_y : 1.0;
        const double scale = (sx < sy ? sx : sy);
        auto to_pt = [&](std::size_t i) {
            const double x = pad + (max_x > 0.0
                                        ? layout[i].x * scale +
                                              (w - max_x * scale) / 2.0
                                        : w / 2.0);
            const double y = pad + (max_y > 0.0
                                        ? layout[i].y * scale +
                                              (h - max_y * scale) / 2.0
                                        : h / 2.0);
            return QPointF(x, y);
        };
        auto atom_pos = [&](int idx) -> QPointF {
            for (std::size_t i = 0; i < mol_.atoms.size(); ++i)
                if (mol_.atoms[i].index == idx) return to_pt(i);
            return QPointF(pad, pad);
        };
        // Bonds first (under atoms).
        for (const auto& b : mol_.bonds) {
            const QPointF a = atom_pos(b.begin);
            const QPointF c = atom_pos(b.end);
            if (b.stereo == osp::BondStereo::Up) {
                QPointF d = c - a;
                const double len =
                    std::max(1.0, std::hypot(d.x(), d.y()));
                QPointF n(-d.y() / len, d.x() / len);
                QPolygonF tri;
                tri << a << (c + n * 5.0) << (c - n * 5.0);
                p.setBrush(Qt::black);
                p.setPen(Qt::black);
                p.drawPolygon(tri);
            } else if (b.stereo == osp::BondStereo::Down) {
                QPen dash(Qt::black);
                dash.setStyle(Qt::DashLine);
                p.setPen(dash);
                p.drawLine(a, c);
            } else {
                QPen pen(Qt::black);
                pen.setWidth(b.order == osp::BondOrder::Triple ? 3 : 2);
                p.setPen(pen);
                p.drawLine(a, c);
                if (b.order == osp::BondOrder::Double ||
                    b.order == osp::BondOrder::Aromatic) {
                    QPointF d = c - a;
                    const double len =
                        std::max(1.0, std::hypot(d.x(), d.y()));
                    QPointF n(-d.y() / len, d.x() / len);
                    p.drawLine(a + n * 3.0, c + n * 3.0);
                }
            }
            if (b.stereo == osp::BondStereo::E ||
                b.stereo == osp::BondStereo::Z ||
                b.stereo == osp::BondStereo::Either ||
                b.stereo == osp::BondStereo::Unknown) {
                const QPointF mid = (a + c) / 2.0;
                p.setPen(Qt::darkBlue);
                p.drawText(mid + QPointF(4, -4),
                           qstr(osp::to_string(b.stereo)));
            }
        }
        // Atoms on top.
        for (std::size_t i = 0; i < mol_.atoms.size(); ++i) {
            const auto& atom = mol_.atoms[i];
            const QPointF pt = to_pt(i);
            p.setBrush(atom.is_stereocentre ? Qt::yellow : Qt::lightGray);
            p.setPen(Qt::black);
            p.drawEllipse(pt, 13, 13);
            QString label = QString::fromStdString(atom.element);
            if (atom.formal_charge > 0)
                label += QStringLiteral("+%1").arg(atom.formal_charge);
            else if (atom.formal_charge < 0)
                label += QString::number(atom.formal_charge);
            p.drawText(QRectF(pt.x() - 13, pt.y() - 8, 26, 16),
                       Qt::AlignCenter, label);
            if (!atom.configuration.empty()) {
                p.setPen(Qt::darkGreen);
                p.drawText(pt + QPointF(14, -10),
                           QString::fromStdString(atom.configuration));
                p.setPen(Qt::black);
            }
            p.setPen(Qt::darkGray);
            p.drawText(pt + QPointF(14, 12),
                       QString::number(atom.index));
            p.setPen(Qt::black);
        }
    }

  private:
    osp::Molecule mol_;
};

osp::StructureFormat gui_format(const QString& text) {
    if (text == QStringLiteral("mol")) return osp::StructureFormat::Mol;
    if (text == QStringLiteral("sdf")) return osp::StructureFormat::Sdf;
    return osp::StructureFormat::Smiles;
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const osp::Dataset ds = osp::make_synthetic_dataset();

    QWidget window;
    window.setWindowTitle(
        QStringLiteral("Organic Synthesis Planner - synthetic fixtures only"));

    auto* layout = new QVBoxLayout(&window);
    layout->addWidget(new QLabel(
        QStringLiteral("Dataset: %1\n%2").arg(ds.name.c_str(), ds.provenance.c_str())));

    auto* controls = new QHBoxLayout();
    auto* objective = new QComboBox();
    for (auto name : {"reagent-cost", "energy", "step-count", "safer-reagents"})
        objective->addItem(QString::fromLatin1(name));
    auto* safer = new QCheckBox(
        QStringLiteral("Prefer safer reagents (exclude unknown hazards)"));
    controls->addWidget(new QLabel(QStringLiteral("Objective:")));
    controls->addWidget(objective);
    controls->addStretch();
    controls->addWidget(safer);
    layout->addLayout(controls);

    auto* table = new QTableWidget();
    table->setColumnCount(6);
    QStringList headers;
    headers << QStringLiteral("Rank") << QStringLiteral("Route")
            << QStringLiteral("Steps") << QStringLiteral("Reagent cost")
            << QStringLiteral("Energy") << QStringLiteral("Hazard notes");
    table->setHorizontalHeaderLabels(headers);
    layout->addWidget(table);

    auto refresh_ranking = [&] {
        osp::RankingRequest req;
        req.primary = osp::parse_objective(objective->currentText().toStdString())
                          .value_or(osp::Objective::ReagentCost);
        req.prefer_safer_reagents = safer->isChecked();
        const osp::RankingResult res = osp::rank_routes(ds, "mol-target", req);
        table->setRowCount(static_cast<int>(res.ranked.size()));
        int rank = 0;
        for (const auto& r : res.ranked) {
            QString hazard;
            if (r.facts.any_caution_hazard) hazard += QStringLiteral("caution-flagged; ");
            if (r.facts.unknown_hazard_reagents > 0)
                hazard += QStringLiteral("%1 reagent(s) hazard-unknown").arg(
                    r.facts.unknown_hazard_reagents);
            if (hazard.isEmpty()) hazard = QStringLiteral("all screened-safer");
            const int row = rank++;
            table->setItem(row, 0, new QTableWidgetItem(QString::number(row + 1)));
            table->setItem(row, 1, new QTableWidgetItem(
                QStringLiteral("%1 [%2]").arg(r.route_name.c_str(), r.route_id.c_str())));
            table->setItem(row, 2, new QTableWidgetItem(QString::number(r.facts.step_count)));
            table->setItem(row, 3, new QTableWidgetItem(money(r.facts.total_cost_usd)));
            table->setItem(row, 4, new QTableWidgetItem(energy(r.facts.total_energy_kj)));
            table->setItem(row, 5, new QTableWidgetItem(hazard));
        }
        if (res.ranked.empty()) {
            table->setRowCount(1);
            table->setItem(0, 1, new QTableWidgetItem(
                res.empty_reason == osp::NoRouteReason::FilteredOut
                    ? QStringLiteral("No eligible routes (safer-reagents filter)")
                    : QStringLiteral("No routes for this target")));
        }
    };
    QObject::connect(objective, &QComboBox::currentTextChanged, refresh_ranking);
    QObject::connect(safer, &QCheckBox::toggled, refresh_ranking);
    refresh_ranking();

    // --- Molecule workbench (OSP-APP-02) -------------------------------
    // Offline editing session: curated starters plus codec-decoded entries.
    // Every GUI action below drives the same Workbench methods the CLI verbs
    // and CTest checks use, so all editing paths are exercised without a
    // display. Codecs: RDKit when compiled, else the dependency-free fixture
    // allowlist for educational examples; the RDKit gap stays explicit.
    // CAS annotations attach via the cache-first resolver (fixtures + local
    // cache, transports disabled offline); cached/source choice and
    // provenance stay visible per entry.
    layout->addWidget(new QLabel(QStringLiteral(
        "Molecule workbench (synthetic fixtures + codec results only)")));

    const QString rdkit_note = qstr(osp::rdkit_adapter_provenance());
    osp::CodecSet active_codecs;
    if (auto rdkit = osp::make_rdkit_codec_set()) {
        active_codecs = *rdkit;
    } else {
        active_codecs = osp::make_fixture_codec_set();
    }
    osp::Workbench wb(active_codecs);
    for (const auto& e : osp::make_synthetic_workbench_entries())
        wb.add_curated(e.molecule, std::string(e.source));

    // Offline CAS resolver state (fixtures + persistent cache when present;
    // transports disabled, no network). Shared by the CAS panel below.
    const osp::LookupTable cas_fixtures =
        osp::make_synthetic_cas_lookup_table();
    const std::string cas_cache_path = osp::cas_cache_default_path();
    std::vector<osp::CasCacheIssue> cas_cache_issues;
    const osp::CasCache cas_cache =
        osp::CasCache::load_file(cas_cache_path, cas_cache_issues);
    const osp::CasResolver cas_resolver(cas_fixtures, cas_cache);

    auto* codecLabel = new QLabel();
    codecLabel->setWordWrap(true);
    QString cache_note =
        QStringLiteral("cas cache: %1 (%2 records)")
            .arg(QString::fromStdString(cas_cache_path),
                 QString::number(cas_cache.size()));
    if (!cas_cache_issues.empty()) {
        int corrupt = 0;
        for (const auto& i : cas_cache_issues)
            if (i.field != "file") ++corrupt;
        if (corrupt > 0)
            cache_note += QStringLiteral(" (%1 corrupt lines skipped)")
                              .arg(corrupt);
    }
    cache_note += QStringLiteral("\ntransports: offline (no network)");
    codecLabel->setText(QStringLiteral("rdkit: %1\nactive: %2\n%3")
                            .arg(rdkit_note,
                                 QString::fromStdString(wb.codec_provenance()),
                                 cache_note));
    layout->addWidget(codecLabel);

    auto* splitter = new QSplitter(Qt::Horizontal);
    layout->addWidget(splitter);

    // Left: entry list + entry actions.
    auto* left = new QWidget();
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->addWidget(new QLabel(QStringLiteral("Entries")));
    auto* entryList = new QListWidget();
    leftLayout->addWidget(entryList);
    auto* entryBtns = new QHBoxLayout();
    auto* removeBtn = new QPushButton(QStringLiteral("Remove"));
    auto* dupBtn = new QPushButton(QStringLiteral("Duplicate"));
    auto* clearBtn = new QPushButton(QStringLiteral("Clear"));
    entryBtns->addWidget(removeBtn);
    entryBtns->addWidget(dupBtn);
    entryBtns->addWidget(clearBtn);
    leftLayout->addLayout(entryBtns);
    auto* newBtns = new QHBoxLayout();
    auto* newIdEdit = new QLineEdit();
    newIdEdit->setPlaceholderText(QStringLiteral("new id"));
    auto* newBtn = new QPushButton(QStringLiteral("New canvas"));
    newBtns->addWidget(newIdEdit);
    newBtns->addWidget(newBtn);
    leftLayout->addLayout(newBtns);
    auto* renameRow = new QHBoxLayout();
    auto* renameEdit = new QLineEdit();
    renameEdit->setPlaceholderText(QStringLiteral("new name"));
    auto* renameBtn = new QPushButton(QStringLiteral("Rename"));
    renameRow->addWidget(renameEdit);
    renameRow->addWidget(renameBtn);
    leftLayout->addLayout(renameRow);
    auto* reidRow = new QHBoxLayout();
    auto* reidEdit = new QLineEdit();
    reidEdit->setPlaceholderText(QStringLiteral("new id"));
    auto* reidBtn = new QPushButton(QStringLiteral("Reidentify"));
    reidRow->addWidget(reidEdit);
    reidRow->addWidget(reidBtn);
    leftLayout->addLayout(reidRow);
    auto* detailLabel = new QLabel();
    detailLabel->setWordWrap(true);
    leftLayout->addWidget(detailLabel);
    splitter->addWidget(left);

    // Right: structure editor + round trips + canvas + manual drawing.
    auto* right = new QWidget();
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->addWidget(new QLabel(QStringLiteral("Structure editor")));
    auto* structEdit = new QTextEdit();
    structEdit->setPlaceholderText(
        QStringLiteral("SMILES (one line) or MOL/SDF block"));
    structEdit->setMaximumHeight(110);
    rightLayout->addWidget(structEdit);
    auto* editRow = new QHBoxLayout();
    auto* formatBox = new QComboBox();
    for (auto name : {"smiles", "mol", "sdf"})
        formatBox->addItem(QString::fromLatin1(name));
    auto* exampleBox = new QComboBox();
    for (const auto& s : osp::fixture_example_smiles())
        exampleBox->addItem(QString::fromStdString(s));
    exampleBox->addItem(QStringLiteral("mol: ethanol fixture"));
    exampleBox->addItem(QStringLiteral("mol: chiral specified fixture"));
    exampleBox->addItem(QStringLiteral("mol: chiral unspecified fixture"));
    exampleBox->addItem(QStringLiteral("mol: mixture fixture"));
    exampleBox->addItem(QStringLiteral("sdf: two-record fixture"));
    auto* loadExBtn = new QPushButton(QStringLiteral("Load example"));
    auto* addBtn = new QPushButton(QStringLiteral("Add"));
    auto* updateBtn = new QPushButton(QStringLiteral("Update selected"));
    editRow->addWidget(formatBox);
    editRow->addWidget(exampleBox);
    editRow->addWidget(loadExBtn);
    editRow->addWidget(addBtn);
    editRow->addWidget(updateBtn);
    rightLayout->addLayout(editRow);
    auto* editStatus = new QLabel();
    editStatus->setWordWrap(true);
    rightLayout->addWidget(editStatus);

    rightLayout->addWidget(new QLabel(QStringLiteral("Round-trip preview")));
    auto* rtRow = new QHBoxLayout();
    auto* rtFormatBox = new QComboBox();
    for (auto name : {"smiles", "mol", "sdf"})
        rtFormatBox->addItem(QString::fromLatin1(name));
    auto* encodeBtn = new QPushButton(QStringLiteral("Encode selected"));
    auto* rtBtn = new QPushButton(QStringLiteral("Round-trip check"));
    rtRow->addWidget(rtFormatBox);
    rtRow->addWidget(encodeBtn);
    rtRow->addWidget(rtBtn);
    rightLayout->addLayout(rtRow);
    auto* previewEdit = new QTextEdit();
    previewEdit->setReadOnly(true);
    previewEdit->setMaximumHeight(110);
    rightLayout->addWidget(previewEdit);
    auto* rtStatus = new QLabel();
    rtStatus->setWordWrap(true);
    rightLayout->addWidget(rtStatus);

    rightLayout->addWidget(
        new QLabel(QStringLiteral("Drawing canvas (schematic)")));
    auto* canvas = new MoleculeCanvas();
    rightLayout->addWidget(canvas);

    auto* drawBox = new QGroupBox(QStringLiteral("Manual drawing"));
    auto* drawLayout = new QVBoxLayout(drawBox);
    auto* atomRow = new QHBoxLayout();
    auto* elemBox = new QComboBox();
    for (auto e : {"C", "N", "O", "H", "S", "P", "F", "Cl", "Br", "I", "Na",
                   "*"})
        elemBox->addItem(QString::fromLatin1(e));
    auto* chargeSpin = new QSpinBox();
    chargeSpin->setRange(-3, 3);
    chargeSpin->setPrefix(QStringLiteral("charge "));
    auto* addAtomBtn = new QPushButton(QStringLiteral("Add atom"));
    auto* rmAtomSpin = new QSpinBox();
    rmAtomSpin->setRange(0, 999);
    rmAtomSpin->setPrefix(QStringLiteral("atom "));
    auto* rmAtomBtn = new QPushButton(QStringLiteral("Remove atom"));
    atomRow->addWidget(elemBox);
    atomRow->addWidget(chargeSpin);
    atomRow->addWidget(addAtomBtn);
    atomRow->addWidget(rmAtomSpin);
    atomRow->addWidget(rmAtomBtn);
    drawLayout->addLayout(atomRow);
    auto* bondRow = new QHBoxLayout();
    auto* beginSpin = new QSpinBox();
    beginSpin->setRange(0, 999);
    beginSpin->setPrefix(QStringLiteral("begin "));
    auto* endSpin = new QSpinBox();
    endSpin->setRange(0, 999);
    endSpin->setPrefix(QStringLiteral("end "));
    auto* orderBox = new QComboBox();
    for (auto o : {"single", "double", "triple", "aromatic"})
        orderBox->addItem(QString::fromLatin1(o));
    auto* addBondBtn = new QPushButton(QStringLiteral("Add bond"));
    auto* rmBondSpin = new QSpinBox();
    rmBondSpin->setRange(0, 999);
    rmBondSpin->setPrefix(QStringLiteral("bond "));
    auto* rmBondBtn = new QPushButton(QStringLiteral("Remove bond"));
    bondRow->addWidget(beginSpin);
    bondRow->addWidget(endSpin);
    bondRow->addWidget(orderBox);
    bondRow->addWidget(addBondBtn);
    bondRow->addWidget(rmBondSpin);
    bondRow->addWidget(rmBondBtn);
    drawLayout->addLayout(bondRow);
    auto* stereoRow = new QHBoxLayout();
    auto* scAtomSpin = new QSpinBox();
    scAtomSpin->setRange(0, 999);
    scAtomSpin->setPrefix(QStringLiteral("atom "));
    auto* centreCheck = new QCheckBox(QStringLiteral("centre"));
    auto* configBox = new QComboBox();
    configBox->addItem(QStringLiteral("(none)"));
    configBox->addItem(QStringLiteral("@"));
    configBox->addItem(QStringLiteral("@@"));
    auto* atomStereoBtn = new QPushButton(QStringLiteral("Set atom stereo"));
    auto* sbBondSpin = new QSpinBox();
    sbBondSpin->setRange(0, 999);
    sbBondSpin->setPrefix(QStringLiteral("bond "));
    auto* sbStereoBox = new QComboBox();
    for (auto s : {"none", "up", "down", "E", "Z", "either", "unknown"})
        sbStereoBox->addItem(QString::fromLatin1(s));
    auto* bondStereoBtn = new QPushButton(QStringLiteral("Set bond stereo"));
    stereoRow->addWidget(scAtomSpin);
    stereoRow->addWidget(centreCheck);
    stereoRow->addWidget(configBox);
    stereoRow->addWidget(atomStereoBtn);
    stereoRow->addWidget(sbBondSpin);
    stereoRow->addWidget(sbStereoBox);
    stereoRow->addWidget(bondStereoBtn);
    drawLayout->addLayout(stereoRow);
    auto* mixRow = new QHBoxLayout();
    auto* fragSpin = new QSpinBox();
    fragSpin->setRange(1, 99);
    fragSpin->setPrefix(QStringLiteral("fragments "));
    auto* mixBtn = new QPushButton(QStringLiteral("Mark mixture"));
    mixRow->addWidget(fragSpin);
    mixRow->addWidget(mixBtn);
    mixRow->addStretch();
    drawLayout->addLayout(mixRow);
    auto* drawStatus = new QLabel();
    drawStatus->setWordWrap(true);
    drawLayout->addWidget(drawStatus);
    rightLayout->addWidget(drawBox);
    splitter->addWidget(right);

    // CAS lookup panel (OSP-APP-02): cache-first offline resolution with
    // explicit selection. Transports disabled (no network); cached/source
    // choice and provenance attach to the selected entry and stay visible.
    auto* casBox = new QGroupBox(QStringLiteral(
        "CAS lookup (offline: fixtures + local cache, explicit selection)"));
    auto* casLayout = new QVBoxLayout(casBox);
    auto* casQueryRow = new QHBoxLayout();
    auto* casQueryEdit = new QLineEdit();
    casQueryEdit->setPlaceholderText(
        QStringLiteral("CAS number or substance name"));
    auto* casLookupBtn = new QPushButton(QStringLiteral("Resolve"));
    casQueryRow->addWidget(casQueryEdit);
    casQueryRow->addWidget(casLookupBtn);
    casLayout->addLayout(casQueryRow);
    auto* casResultList = new QListWidget();
    casResultList->setMaximumHeight(90);
    casLayout->addWidget(casResultList);
    auto* casAttachRow = new QHBoxLayout();
    auto* casAttachBtn = new QPushButton(QStringLiteral("Attach selected"));
    auto* casClearBtn = new QPushButton(QStringLiteral("Clear CAS"));
    casAttachRow->addWidget(casAttachBtn);
    casAttachRow->addWidget(casClearBtn);
    casAttachRow->addStretch();
    casLayout->addLayout(casAttachRow);
    auto* casStatus = new QLabel();
    casStatus->setWordWrap(true);
    casStatus->setText(QStringLiteral(
        "resolve a query, then attach an explicit candidate to the selected "
        "entry (ambiguous matches are never auto-picked)"));
    casLayout->addWidget(casStatus);
    layout->addWidget(casBox);

    auto* wbStatus = new QLabel();
    wbStatus->setWordWrap(true);
    layout->addWidget(wbStatus);

    auto selected_index = [&]() -> int { return entryList->currentRow(); };

    auto wbRefresh = [&] {
        const int keep = entryList->currentRow();
        entryList->blockSignals(true);
        entryList->clear();
        for (const auto& e : wb.entries()) {
            const auto& m = e.molecule;
            QString mix;
            if (!m.mixture_known)
                mix = QStringLiteral("mix=unknown");
            else if (m.is_mixture)
                mix = QStringLiteral("mix=yes(%1)").arg(m.fragment_count);
            else
                mix = QStringLiteral("mix=no");
            entryList->addItem(
                QStringLiteral("%1  [%2]  stereo=%3  %4  atoms=%5 bonds=%6")
                    .arg(e.molecule.id.c_str(), e.molecule.name.c_str(),
                         qstr(osp::to_string(e.molecule.stereo)), mix,
                         QString::number(e.molecule.atoms.size()),
                         QString::number(e.molecule.bonds.size())));
        }
        if (keep >= 0 && keep < entryList->count())
            entryList->setCurrentRow(keep);
        else if (entryList->count() > 0 && entryList->currentRow() < 0)
            entryList->setCurrentRow(0);
        entryList->blockSignals(false);
        const int sel = entryList->currentRow();
        if (sel >= 0 && static_cast<std::size_t>(sel) < wb.entries().size()) {
            const auto& e = wb.entries()[static_cast<std::size_t>(sel)];
            const auto& m = e.molecule;
            detailLabel->setText(
                QStringLiteral("id=%1 name=%2\nstereo=%3 atoms=%4 bonds=%5 "
                               "centres=%6\nmixture: known=%7 is_mix=%8 "
                               "fragments=%9\nsource=%10 format=%11\ncodec=%12\n"
                               "cas=%13")
                    .arg(m.id.c_str(), m.name.c_str(),
                         qstr(osp::to_string(m.stereo)),
                         QString::number(m.atoms.size()),
                         QString::number(m.bonds.size()),
                         QString::number(m.stereocentre_count()),
                         m.mixture_known ? QStringLiteral("yes")
                                         : QStringLiteral("no"),
                         m.is_mixture ? QStringLiteral("yes")
                                      : QStringLiteral("no"),
                         QString::number(m.fragment_count),
                         e.source.c_str(),
                         e.format.has_value()
                             ? qstr(osp::to_string(*e.format))
                             : QStringLiteral("(curated/manual)"),
                         m.codec_provenance.empty()
                             ? QStringLiteral("(none)")
                             : QString::fromStdString(m.codec_provenance),
                         QString::fromStdString(wb.cas_summary(
                             static_cast<std::size_t>(sel)))));
            canvas->set_molecule(m);
        } else {
            detailLabel->setText(QStringLiteral("(no entry selected)"));
            canvas->set_molecule(osp::Molecule{});
        }
        const auto issues = wb.validate();
        QString status =
            QStringLiteral("validation: %1 (%2 entries)")
                .arg(issues.empty() ? QStringLiteral("ok")
                                    : QStringLiteral("%1 issue(s)").arg(
                                          issues.size()),
                     QString::number(wb.size()));
        for (const auto& issue : issues)
            status += QStringLiteral("\n[%1: %2]")
                          .arg(issue.molecule_id.c_str(),
                               issue.message.c_str());
        wbStatus->setText(status);
    };

    QObject::connect(entryList, &QListWidget::currentRowChanged,
                     [&](int) { wbRefresh(); });
    QObject::connect(loadExBtn, &QPushButton::clicked, [&] {
        const QString ex = exampleBox->currentText();
        if (ex == QStringLiteral("mol: ethanol fixture")) {
            structEdit->setPlainText(
                QString::fromStdString(osp::fixture_mol_ethanol()));
            formatBox->setCurrentText(QStringLiteral("mol"));
        } else if (ex == QStringLiteral("mol: chiral specified fixture")) {
            structEdit->setPlainText(
                QString::fromStdString(osp::fixture_mol_chiral_specified()));
            formatBox->setCurrentText(QStringLiteral("mol"));
        } else if (ex == QStringLiteral("mol: chiral unspecified fixture")) {
            structEdit->setPlainText(QString::fromStdString(
                osp::fixture_mol_chiral_unspecified()));
            formatBox->setCurrentText(QStringLiteral("mol"));
        } else if (ex == QStringLiteral("mol: mixture fixture")) {
            structEdit->setPlainText(
                QString::fromStdString(osp::fixture_mol_mixture()));
            formatBox->setCurrentText(QStringLiteral("mol"));
        } else if (ex == QStringLiteral("sdf: two-record fixture")) {
            structEdit->setPlainText(
                QString::fromStdString(osp::fixture_sdf_two_records()));
            formatBox->setCurrentText(QStringLiteral("sdf"));
        } else {
            structEdit->setPlainText(ex);
            formatBox->setCurrentText(QStringLiteral("smiles"));
        }
        editStatus->setText(QStringLiteral("example loaded"));
    });
    QObject::connect(addBtn, &QPushButton::clicked, [&] {
        const std::string text = structEdit->toPlainText().toStdString();
        if (text.empty() ||
            text.find_first_not_of(" \t\r\n") == std::string::npos) {
            editStatus->setText(
                QStringLiteral("add: empty structure string (nothing added)"));
            return;
        }
        const osp::DecodeStatus st = wb.add_from_structure(
            text, gui_format(formatBox->currentText()), "gui:manual-entry");
        if (st == osp::DecodeStatus::Ok) {
            structEdit->clear();
            editStatus->setText(QStringLiteral("add: ok"));
            wbRefresh();
        } else {
            editStatus->setText(QStringLiteral("add failed: %1")
                                    .arg(qstr(osp::to_string(st))));
        }
    });
    QObject::connect(updateBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            editStatus->setText(
                QStringLiteral("update: no entry selected"));
            return;
        }
        const std::string text = structEdit->toPlainText().toStdString();
        if (text.empty() ||
            text.find_first_not_of(" \t\r\n") == std::string::npos) {
            editStatus->setText(QStringLiteral(
                "update: empty structure string (nothing changed)"));
            return;
        }
        const osp::DecodeStatus st = wb.update_from_structure(
            static_cast<std::size_t>(sel), text,
            gui_format(formatBox->currentText()), "gui:manual-edit");
        editStatus->setText(st == osp::DecodeStatus::Ok
                                ? QStringLiteral("update: ok")
                                : QStringLiteral("update failed: %1")
                                      .arg(qstr(osp::to_string(st))));
        wbRefresh();
    });
    QObject::connect(removeBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0 || !wb.remove_entry(static_cast<std::size_t>(sel))) {
            editStatus->setText(QStringLiteral("remove: no entry selected"));
            return;
        }
        editStatus->setText(QStringLiteral("remove: ok"));
        wbRefresh();
    });
    QObject::connect(clearBtn, &QPushButton::clicked, [&] {
        wb.clear();
        editStatus->setText(QStringLiteral("clear: ok"));
        wbRefresh();
    });
    QObject::connect(dupBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            editStatus->setText(
                QStringLiteral("duplicate: no entry selected"));
            return;
        }
        const std::string base =
            wb.entries()[static_cast<std::size_t>(sel)].molecule.id;
        std::string cand = base + "-copy";
        int n = 2;
        while (wb.find_by_id(cand).has_value())
            cand = base + "-copy" + std::to_string(n++);
        if (wb.duplicate_entry(static_cast<std::size_t>(sel), cand)) {
            editStatus->setText(
                QStringLiteral("duplicate: ok (%1)").arg(cand.c_str()));
            wbRefresh();
        } else {
            editStatus->setText(QStringLiteral("duplicate failed"));
        }
    });
    QObject::connect(newBtn, &QPushButton::clicked, [&] {
        std::string id = newIdEdit->text().toStdString();
        if (id.empty()) {
            int n = 1;
            while (wb.find_by_id("drawing-" + std::to_string(n)).has_value())
                ++n;
            id = "drawing-" + std::to_string(n);
        }
        wb.add_empty(id, "Drawing " + id, "gui:manual-drawing");
        newIdEdit->clear();
        editStatus->setText(
            QStringLiteral("new canvas: ok (%1)").arg(id.c_str()));
        wbRefresh();
    });
    QObject::connect(renameBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        const std::string name = renameEdit->text().toStdString();
        if (sel < 0 || !wb.rename_entry(static_cast<std::size_t>(sel), name)) {
            editStatus->setText(QStringLiteral(
                "rename: need a selected entry and a non-empty name"));
            return;
        }
        renameEdit->clear();
        editStatus->setText(QStringLiteral("rename: ok"));
        wbRefresh();
    });
    QObject::connect(reidBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        const std::string nid = reidEdit->text().toStdString();
        if (sel < 0 || !wb.reidentify_entry(static_cast<std::size_t>(sel), nid)) {
            editStatus->setText(QStringLiteral(
                "reidentify: need a selected entry and a non-empty id"));
            return;
        }
        reidEdit->clear();
        editStatus->setText(QStringLiteral("reidentify: ok"));
        wbRefresh();
    });
    QObject::connect(encodeBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            rtStatus->setText(QStringLiteral("encode: no entry selected"));
            return;
        }
        std::string detail;
        const auto text = wb.encode_entry(static_cast<std::size_t>(sel),
                                          gui_format(rtFormatBox->currentText()),
                                          detail);
        if (text) {
            previewEdit->setPlainText(QString::fromStdString(*text));
            rtStatus->setText(
                QStringLiteral("encode: ok (%1)").arg(detail.c_str()));
        } else {
            previewEdit->clear();
            rtStatus->setText(
                QStringLiteral("encode failed: %1").arg(detail.c_str()));
        }
    });
    QObject::connect(rtBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            rtStatus->setText(QStringLiteral("round trip: no entry selected"));
            return;
        }
        const osp::RoundTripReport rep = wb.round_trip_entry(
            static_cast<std::size_t>(sel),
            gui_format(rtFormatBox->currentText()));
        previewEdit->setPlainText(QString::fromStdString(rep.encoded_text));
        rtStatus->setText(QStringLiteral("%1: %2")
                              .arg(rep.stable() ? QStringLiteral("STABLE")
                                                : QStringLiteral("UNSTABLE"),
                                   QString::fromStdString(rep.detail)));
    });
    QObject::connect(addAtomBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            drawStatus->setText(QStringLiteral("add atom: no entry selected"));
            return;
        }
        const bool ok = wb.add_atom_to_entry(
            static_cast<std::size_t>(sel),
            elemBox->currentText().toStdString(), chargeSpin->value(), false);
        drawStatus->setText(ok ? QStringLiteral("add atom: ok")
                               : QStringLiteral("add atom failed"));
        wbRefresh();
    });
    QObject::connect(rmAtomBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            drawStatus->setText(
                QStringLiteral("remove atom: no entry selected"));
            return;
        }
        const bool ok = wb.remove_atom_from_entry(
            static_cast<std::size_t>(sel), rmAtomSpin->value());
        drawStatus->setText(ok ? QStringLiteral("remove atom: ok")
                               : QStringLiteral("remove atom failed "
                                                "(bad atom index?)"));
        wbRefresh();
    });
    QObject::connect(addBondBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            drawStatus->setText(QStringLiteral("add bond: no entry selected"));
            return;
        }
        osp::BondOrder order = osp::BondOrder::Single;
        const QString o = orderBox->currentText();
        if (o == QStringLiteral("double"))
            order = osp::BondOrder::Double;
        else if (o == QStringLiteral("triple"))
            order = osp::BondOrder::Triple;
        else if (o == QStringLiteral("aromatic"))
            order = osp::BondOrder::Aromatic;
        const bool ok = wb.add_bond_to_entry(
            static_cast<std::size_t>(sel), beginSpin->value(),
            endSpin->value(), order, osp::BondStereo::None);
        drawStatus->setText(ok ? QStringLiteral("add bond: ok")
                               : QStringLiteral("add bond failed (bad indices "
                                                "or duplicate?)"));
        wbRefresh();
    });
    QObject::connect(rmBondBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            drawStatus->setText(
                QStringLiteral("remove bond: no entry selected"));
            return;
        }
        const bool ok = wb.remove_bond_from_entry(
            static_cast<std::size_t>(sel),
            static_cast<std::size_t>(rmBondSpin->value()));
        drawStatus->setText(ok ? QStringLiteral("remove bond: ok")
                               : QStringLiteral("remove bond failed "
                                                "(bad bond index?)"));
        wbRefresh();
    });
    QObject::connect(atomStereoBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            drawStatus->setText(
                QStringLiteral("atom stereo: no entry selected"));
            return;
        }
        std::string cfg;
        if (configBox->currentText() != QStringLiteral("(none)"))
            cfg = configBox->currentText().toStdString();
        const bool ok = wb.set_atom_stereo(
            static_cast<std::size_t>(sel), scAtomSpin->value(),
            centreCheck->isChecked(), cfg);
        drawStatus->setText(ok ? QStringLiteral("atom stereo: ok")
                               : QStringLiteral("atom stereo failed "
                                                "(bad atom index?)"));
        wbRefresh();
    });
    QObject::connect(bondStereoBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            drawStatus->setText(
                QStringLiteral("bond stereo: no entry selected"));
            return;
        }
        osp::BondStereo st = osp::BondStereo::None;
        const QString s = sbStereoBox->currentText();
        if (s == QStringLiteral("up"))
            st = osp::BondStereo::Up;
        else if (s == QStringLiteral("down"))
            st = osp::BondStereo::Down;
        else if (s == QStringLiteral("E"))
            st = osp::BondStereo::E;
        else if (s == QStringLiteral("Z"))
            st = osp::BondStereo::Z;
        else if (s == QStringLiteral("either"))
            st = osp::BondStereo::Either;
        else if (s == QStringLiteral("unknown"))
            st = osp::BondStereo::Unknown;
        const bool ok = wb.set_bond_stereo(
            static_cast<std::size_t>(sel),
            static_cast<std::size_t>(sbBondSpin->value()), st);
        drawStatus->setText(ok ? QStringLiteral("bond stereo: ok")
                               : QStringLiteral("bond stereo failed "
                                                "(bad bond index?)"));
        wbRefresh();
    });
    QObject::connect(mixBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            drawStatus->setText(QStringLiteral("mixture: no entry selected"));
            return;
        }
        const bool ok = wb.set_entry_mixture(
            static_cast<std::size_t>(sel),
            static_cast<std::size_t>(fragSpin->value()));
        drawStatus->setText(ok ? QStringLiteral("mixture: ok")
                               : QStringLiteral("mixture failed"));
        wbRefresh();
    });
    // Last resolution kept for explicit attach (never auto-picked).
    auto cas_last = std::make_shared<osp::CasResolution>();
    QObject::connect(casLookupBtn, &QPushButton::clicked, [&] {
        const std::string q = casQueryEdit->text().toStdString();
        if (q.empty() ||
            q.find_first_not_of(" \t\r\n") == std::string::npos) {
            casStatus->setText(
                QStringLiteral("resolve: empty query (nothing resolved)"));
            return;
        }
        *cas_last = cas_resolver.resolve(q);
        casResultList->clear();
        int rank = 0;
        for (const auto& hit : cas_last->merged.candidates) {
            const auto& rec = hit.record;
            casResultList->addItem(
                QStringLiteral("#%1 %2 %3 [%4, %5] %6")
                    .arg(rank++)
                    .arg(QString::fromStdString(rec.preferred_name),
                         QString::fromStdString(rec.cas.dotted()),
                         qstr(osp::to_string(rec.confidence)),
                         qstr(osp::to_string(hit.kind)),
                         QString::fromStdString(
                             osp::substance_summary(rec))));
        }
        QString note = QStringLiteral("chosen=%1%2 candidates=%3 ambiguous=%4")
                           .arg(qstr(osp::to_string(cas_last->chosen_source)),
                                cas_last->from_cache
                                    ? QStringLiteral(" (cached)")
                                    : QStringLiteral(" (not cached)"),
                                QString::number(
                                    cas_last->merged.candidates.size()),
                                cas_last->merged.ambiguous
                                    ? QStringLiteral("yes")
                                    : QStringLiteral("no"));
        note += QStringLiteral("\n%1").arg(
            QString::fromStdString(cas_last->provenance));
        casStatus->setText(note);
        if (!cas_last->merged.candidates.empty())
            casResultList->setCurrentRow(0);
    });
    QObject::connect(casAttachBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            casStatus->setText(
                QStringLiteral("attach: no entry selected"));
            return;
        }
        if (cas_last->merged.candidates.empty()) {
            casStatus->setText(QStringLiteral(
                "attach: no resolution yet (resolve a query first)"));
            return;
        }
        const int row = casResultList->currentRow();
        if (row < 0 || static_cast<std::size_t>(row) >=
                           cas_last->merged.candidates.size()) {
            casStatus->setText(QStringLiteral(
                "attach: no candidate selected (explicit choice required)"));
            return;
        }
        std::string prov;
        const std::optional<osp::LookupRecord> rec =
            cas_resolver.select(*cas_last, static_cast<std::size_t>(row),
                                prov);
        if (!rec) {
            casStatus->setText(QString::fromStdString(prov));
            return;
        }
        const bool ok = wb.attach_cas_record(
            static_cast<std::size_t>(sel), *rec, cas_last->chosen_source,
            cas_last->from_cache, cas_last->merged.ambiguous,
            cas_last->merged.candidates.size(), prov, cas_last->query);
        casStatus->setText(ok ? QStringLiteral("attach: ok (%1)")
                                   .arg(QString::fromStdString(
                                       wb.cas_source_label(
                                           static_cast<std::size_t>(sel))))
                             : QStringLiteral("attach failed"));
        wbRefresh();
    });
    QObject::connect(casClearBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0 || !wb.clear_cas_annotation(static_cast<std::size_t>(sel))) {
            casStatus->setText(
                QStringLiteral("clear: no entry selected"));
            return;
        }
        casStatus->setText(QStringLiteral("clear: ok"));
        wbRefresh();
    });

    // --- Approved route search + comparison (OSP-APP-04) -----------------
    // Bounded search over the supported, reviewed low-risk route graph with
    // all four objectives, batch heat/energy, inventory price provenance and
    // explicit abstentions. Targets include workbench entry ids: workbench-
    // only ids abstain as unsupported-target (approved fixtures only), which
    // keeps the workbench/search connection explicit. Same compare_routes()
    // entry point as the CLI and the CTest checks; offscreen-safe.
    auto* routeBox = new QGroupBox(QStringLiteral(
        "Route search (approved fixtures, bounded; targets incl. workbench)"));
    auto* routeLayout = new QVBoxLayout(routeBox);
    auto* routeTop = new QHBoxLayout();
    auto* targetBox = new QComboBox();
    targetBox->setMinimumWidth(180);
    auto* searchObjective = new QComboBox();
    for (auto name : {"reagent-cost", "energy", "step-count", "safer-reagents"})
        searchObjective->addItem(QString::fromLatin1(name));
    auto* searchSafer = new QCheckBox(
        QStringLiteral("Prefer safer reagents"));
    auto* refreshTargetsBtn = new QPushButton(QStringLiteral("Refresh targets"));
    routeTop->addWidget(new QLabel(QStringLiteral("Target:")));
    routeTop->addWidget(targetBox);
    routeTop->addWidget(new QLabel(QStringLiteral("Objective:")));
    routeTop->addWidget(searchObjective);
    routeTop->addWidget(searchSafer);
    routeTop->addWidget(refreshTargetsBtn);
    routeTop->addStretch();
    routeLayout->addLayout(routeTop);
    auto* routeProvLabel = new QLabel();
    routeProvLabel->setWordWrap(true);
    routeProvLabel->setText(
        QStringLiteral("approved: %1").arg(qstr(osp::approved_route_provenance())));
    routeLayout->addWidget(routeProvLabel);
    auto* searchTable = new QTableWidget();
    searchTable->setColumnCount(8);
    QStringList searchHeaders;
    searchHeaders << QStringLiteral("Rank") << QStringLiteral("Route")
                  << QStringLiteral("Steps") << QStringLiteral("Reagent cost")
                  << QStringLiteral("Mol energy") << QStringLiteral("Thermal")
                  << QStringLiteral("Safer") << QStringLiteral("Evidence");
    searchTable->setHorizontalHeaderLabels(searchHeaders);
    searchTable->setMaximumHeight(160);
    routeLayout->addWidget(searchTable);
    auto* searchDetail = new QTextEdit();
    searchDetail->setReadOnly(true);
    searchDetail->setMaximumHeight(150);
    routeLayout->addWidget(searchDetail);
    auto* routeStatus = new QLabel();
    routeStatus->setWordWrap(true);
    routeLayout->addWidget(routeStatus);
    layout->addWidget(routeBox);

    const osp::TemplateCorpus approved_corpus_gui = osp::make_approved_corpus();
    const osp::Inventory approved_inv_gui = osp::make_approved_inventory();
    auto last_search =
        std::make_shared<osp::RouteComparison>();

    auto refresh_search_targets = [&] {
        const QString keep = targetBox->currentText();
        targetBox->blockSignals(true);
        targetBox->clear();
        for (const auto& m : ds.molecules)
            targetBox->addItem(QString::fromStdString(m.id));
        for (const auto& e : wb.entries()) {
            const QString id = QString::fromStdString(e.molecule.id);
            bool known = false;
            for (int i = 0; i < targetBox->count(); ++i)
                if (targetBox->itemText(i) == id) {
                    known = true;
                    break;
                }
            if (!known) targetBox->addItem(id);
        }
        int restore = targetBox->findText(keep);
        if (restore < 0) restore = targetBox->findText(QStringLiteral("mol-target"));
        if (restore < 0 && targetBox->count() > 0) restore = 0;
        if (restore >= 0) targetBox->setCurrentIndex(restore);
        targetBox->blockSignals(false);
    };

    auto show_search_row = [&](int row) {
        if (last_search->abstention.abstained) {
            searchDetail->setPlainText(
                QString::fromStdString(osp::format_abstention(last_search->abstention)));
            return;
        }
        if (last_search->compared.empty()) {
            const auto& rep = last_search->search;
            QString msg =
                rep.empty_reason == osp::NoRouteReason::FilteredOut
                    ? QStringLiteral("No eligible routes (safer-reagents filter removed %1).")
                          .arg(rep.filtered_out_count)
                    : QStringLiteral("No candidate routes for this target.");
            msg += QStringLiteral("\nprovenance: %1")
                       .arg(QString::fromStdString(last_search->provenance));
            searchDetail->setPlainText(msg);
            return;
        }
        if (row < 0 ||
            static_cast<std::size_t>(row) >= last_search->compared.size())
            row = 0;
        const auto& cr =
            last_search->compared[static_cast<std::size_t>(row)];
        std::string text =
            osp::format_compared_route(ds, cr) + "\n" +
            "heat: " + osp::format_thermal(cr.thermal) + "\n" +
            "accounting: " + osp::format_accounting(cr.accounting) + "\n" +
            "material: " + osp::format_material(cr.accounting.material) + "\n" +
            "scaled-cost: " + osp::format_scaled_cost(cr.accounting.costs) +
            "\n" + "utility: " + osp::format_utility(cr.accounting.utility) +
            "\n" + "safer: " + cr.safer_detail + "\n" + "evidence: " +
            cr.evidence_note + "\n";
        for (const auto& s : cr.route.steps)
            text += "step d" + std::to_string(s.depth) + " " + s.template_name +
                    " [" + s.template_id + "] scope=" + s.scope + " review=" +
                    s.review_ref + "\n";
        for (const auto& line : cr.inventory_lines)
            text += "stock: " + osp::format_inventory_line(line) + "\n";
        for (const auto& u : cr.route.unresolved)
            text += "UNRESOLVED " + u.molecule_id + " (" +
                    std::string(osp::to_string(u.reason)) + ")\n";
        text += "confidence: " + std::string(osp::to_string(cr.uncertainty.overall)) +
                "\n";
        for (const auto& note : cr.uncertainty.notes)
            text += "uncertainty: " + note + "\n";
        text += "step-evidence: complete=" +
                std::string(osp::step_evidence_complete(cr.step_evidence)
                                ? "yes"
                                : "no") +
                " unknowns=" + std::to_string(cr.step_evidence.unknown_fields) +
                " unsupported=" +
                std::to_string(cr.step_evidence.unsupported_count) +
                " false-positives=" +
                std::to_string(cr.step_evidence.false_positive_count) + "\n";
        for (const auto& p : cr.step_evidence.steps) {
            text += "groups: " + osp::format_group_check(p.groups) + "\n";
            text += "conditions: " + osp::format_conditions(p.conditions) +
                    "\n";
            text += "byproducts: " + osp::format_byproducts(p.byproducts) +
                    "\n";
            text +=
                "separation: " + osp::format_separation(p.separation) + "\n";
        }
        for (const auto& note : cr.step_evidence.notes)
            text += "step-note: " + note + "\n";
        searchDetail->setPlainText(QString::fromStdString(text));
    };

    auto refresh_search_results = [&] {
        const std::string target = targetBox->currentText().toStdString();
        osp::SearchOptions opt;
        opt.primary =
            osp::parse_objective(searchObjective->currentText().toStdString())
                .value_or(osp::Objective::ReagentCost);
        opt.prefer_safer_reagents = searchSafer->isChecked();
        *last_search = osp::compare_routes(target, osp::SearchBounds{}, opt);
        const auto& rep = last_search->search;
        QString status =
            QStringLiteral("support: %1")
                .arg(QString::fromStdString(osp::support_detail(
                    ds, approved_corpus_gui, approved_inv_gui, target)));
        status += QStringLiteral("\nexpansions=%1 considered=%2 bounds_hit=%3")
                      .arg(rep.expansions_used)
                      .arg(rep.templates_considered)
                      .arg(rep.bounds_hit ? QStringLiteral("yes")
                                          : QStringLiteral("no"));
        if (!rep.stop_reasons.empty()) {
            QString stops;
            for (auto s : rep.stop_reasons) {
                if (!stops.isEmpty()) stops += QStringLiteral(",");
                stops += qstr(osp::to_string(s));
            }
            status += QStringLiteral(" stops=%1").arg(stops);
        }
        if (last_search->abstention.abstained) {
            searchTable->setRowCount(1);
            searchTable->setItem(0, 1, new QTableWidgetItem(QString::fromStdString(
                                            osp::format_abstention(
                                                last_search->abstention))));
            status += QStringLiteral("\n%1").arg(QString::fromStdString(
                osp::format_abstention(last_search->abstention)));
            routeStatus->setText(status);
            show_search_row(-1);
            return;
        }
        if (last_search->compared.empty()) {
            searchTable->setRowCount(1);
            searchTable->setItem(
                0, 1,
                new QTableWidgetItem(
                    rep.empty_reason == osp::NoRouteReason::FilteredOut
                        ? QStringLiteral(
                              "No eligible routes (safer-reagents filter)")
                        : QStringLiteral("No routes for this target")));
            routeStatus->setText(status);
            show_search_row(-1);
            return;
        }
        searchTable->setRowCount(
            static_cast<int>(last_search->compared.size()));
        int rank = 0;
        for (const auto& cr : last_search->compared) {
            const int row = rank++;
            searchTable->setItem(row, 0,
                                 new QTableWidgetItem(QString::number(row + 1)));
            searchTable->setItem(
                row, 1,
                new QTableWidgetItem(QString::fromStdString(cr.route.id)));
            searchTable->setItem(row, 2,
                                 new QTableWidgetItem(QString::number(
                                     cr.route.facts.step_count)));
            searchTable->setItem(
                row, 3,
                new QTableWidgetItem(QString::fromStdString(
                    osp::format_money(cr.route.facts.total_cost_usd))));
            searchTable->setItem(
                row, 4,
                new QTableWidgetItem(QString::fromStdString(
                    osp::format_energy_per_mol(cr.route.facts.total_energy_kj))));
            searchTable->setItem(
                row, 5,
                new QTableWidgetItem(QString::fromStdString(
                    osp::format_energy_kj(cr.thermal.total_energy_kj))));
            searchTable->setItem(
                row, 6,
                new QTableWidgetItem(
                    cr.safer_eligible ? QStringLiteral("eligible")
                                      : QStringLiteral("INELIGIBLE")));
            searchTable->setItem(
                row, 7,
                new QTableWidgetItem(
                    cr.evidence_complete ? QStringLiteral("complete")
                                         : QStringLiteral("INCOMPLETE")));
        }
        if (rep.ties_present)
            status += QStringLiteral("\nties present; order stable by id.");
        if (rep.filtered_out_count > 0)
            status += QStringLiteral("\nfiltered out: %1 route(s).")
                          .arg(rep.filtered_out_count);
        routeStatus->setText(status);
        show_search_row(0);
    };

    QObject::connect(targetBox, &QComboBox::currentTextChanged,
                     [&](const QString&) { refresh_search_results(); });
    QObject::connect(searchObjective, &QComboBox::currentTextChanged,
                     [&](const QString&) { refresh_search_results(); });
    QObject::connect(searchSafer, &QCheckBox::toggled,
                     [&](bool) { refresh_search_results(); });
    QObject::connect(refreshTargetsBtn, &QPushButton::clicked, [&] {
        refresh_search_targets();
        refresh_search_results();
    });
    QObject::connect(searchTable, &QTableWidget::cellClicked,
                     [&](int row, int) { show_search_row(row); });

    refresh_search_targets();
    refresh_search_results();

    wbRefresh();
    window.resize(1180, 860);
    window.show();
    return app.exec();
}
