// Organic Synthesis Planner - Qt 6 Widgets shell (first draft stub).
// SPDX-License-Identifier: Apache-2.0
//
// Configure-optional: built only when OSP_BUILD_GUI=ON and a local Qt 6 is
// found. Shows the synthetic fixture routes for the selected objective and
// the safer-reagents toggle. All values are synthetic fixtures.
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTableWidget>
#include <QCheckBox>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QWidget>

#include "core/osp/fixtures.hpp"
#include "core/osp/ranking.hpp"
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

    auto refresh = [&] {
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
    QObject::connect(objective, &QComboBox::currentTextChanged, refresh);
    QObject::connect(safer, &QCheckBox::toggled, refresh);
    refresh();

    // --- Molecule workbench (OSP-BUILD-02) -------------------------------
    // Offline editing session over curated synthetic fixtures. Structure
    // strings decode only through the injected RDKit adapter; without it
    // (core-only build) every attempt reports CodecUnavailable and the
    // gap is shown explicitly - never silently ignored.
    layout->addWidget(new QLabel(QStringLiteral(
        "Molecule workbench (synthetic fixtures only)")));

    osp::Workbench wb(osp::make_rdkit_codec().value_or(osp::StructureCodec{}));
    for (const auto& e : osp::make_synthetic_workbench_entries())
        wb.add_curated(e.molecule, std::string(e.source));

    auto* wbList = new QListWidget();
    layout->addWidget(wbList);

    auto* wbControls = new QHBoxLayout();
    auto* structEdit = new QLineEdit();
    structEdit->setPlaceholderText(QStringLiteral("structure string"));
    auto* formatBox = new QComboBox();
    for (auto name : {"smiles", "mol", "sdf"})
        formatBox->addItem(QString::fromLatin1(name));
    auto* addBtn = new QPushButton(QStringLiteral("Add from structure"));
    wbControls->addWidget(structEdit);
    wbControls->addWidget(formatBox);
    wbControls->addWidget(addBtn);
    layout->addLayout(wbControls);

    auto* wbStatus = new QLabel();
    layout->addWidget(wbStatus);

    // Single source for the codec label; re-evaluated on every refresh so
    // no dangling reference to a temporary string_view is ever held.
    auto codec_note = [] {
        return QStringLiteral("codec: %1")
            .arg(QString::fromUtf8(osp::rdkit_adapter_provenance().data(),
                                   static_cast<int>(
                                       osp::rdkit_adapter_provenance().size())));
    };

    auto wbRefresh = [&] {
        wbList->clear();
        for (const auto& e : wb.entries()) {
            wbList->addItem(QStringLiteral("%1  [%2]  stereo=%3  src=%4")
                                .arg(e.molecule.id.c_str(),
                                     e.molecule.name.c_str(),
                                     QString::fromStdString(std::string(osp::to_string(e.molecule.stereo))),
                                     e.source.c_str()));
        }
        const auto issues = wb.validate();
        QString status = codec_note();
        if (issues.empty()) {
            status += QStringLiteral("  |  validation: ok (%1 entries)")
                          .arg(wb.size());
        } else {
            status += QStringLiteral("  |  validation issues:");
            for (const auto& issue : issues)
                status += QStringLiteral(" [%1: %2]")
                              .arg(issue.molecule_id.c_str(),
                                   issue.message.c_str());
        }
        wbStatus->setText(status);
    };

    QObject::connect(addBtn, &QPushButton::clicked, [&] {
        const std::string text = structEdit->text().toStdString();
        if (text.empty()) {
            wbStatus->setText(codec_note() + QStringLiteral(
                "  |  add: empty structure string (nothing added)"));
            return;
        }
        const osp::StructureFormat format =
            formatBox->currentText() == QStringLiteral("mol")
                ? osp::StructureFormat::Mol
                : (formatBox->currentText() == QStringLiteral("sdf")
                       ? osp::StructureFormat::Sdf
                       : osp::StructureFormat::Smiles);
        const osp::DecodeStatus st = wb.add_from_structure(
            text, format, "gui:manual-entry");
        if (st == osp::DecodeStatus::Ok) {
            structEdit->clear();
            wbRefresh();
        } else {
            wbStatus->setText(codec_note() + QStringLiteral(
                "  |  add failed: %1").arg(
                QString::fromUtf8(osp::to_string(st).data(),
                                  static_cast<int>(
                                      osp::to_string(st).size()))));
        }
    });
    wbRefresh();

    window.resize(900, 480);
    window.show();
    return app.exec();
}
