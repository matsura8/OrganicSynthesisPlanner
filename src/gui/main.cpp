// Organic Synthesis Planner - Qt 6 desktop shell (OSP-APP-04, reorganised
// OSP-UI-01).
// SPDX-License-Identifier: Apache-2.0
//
// Configure-optional: built only when OSP_BUILD_GUI=ON and a local Qt 6 is
// found. One main window with task tabs instead of a single long page:
//   Routes       - bounded route search + comparison over approved fixtures
//                  (all four objectives, batch heat/energy, inventory price
//                  provenance, explicit abstentions) and the synthetic
//                  dataset reference ranking, sharing one set of controls.
//   Molecules    - workbench entries, structure input (SMILES/MOL/SDF),
//                  export and validated round trips.
//   Drawing      - schematic canvas with manual atom/bond/stereo editing.
//   CAS lookup   - cache-first offline resolution with explicit selection
//                  (ambiguous results are never preselected).
//   Servers      - connection settings and live status for the remote AI
//                  (llama.cpp) server and the compute coordinator, incl.
//                  the number and identities of connected remote clients.
//                  Nothing connects until the user clicks a button.
//   About        - dataset, codec, cache and provenance details.
// All values are synthetic fixtures, cache records or codec results over
// user-supplied structures; offline and CPU-only (transports disabled, no
// network). No Q_OBJECT classes, so no MOC step is needed.
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFileDialog>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QInputDialog>
#include <QScrollArea>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSysInfo>
#include <QTimer>
#include <QComboBox>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLocale>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMainWindow>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextEdit>
#include <QVBoxLayout>
#include <QWidget>

#include <QPainter>
#include <QPaintEvent>
#ifdef OSP_GUI_HAS_QTNETWORK
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslSocket>
#include <QTcpSocket>
#include <QUrl>
#endif
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <future>
#include <optional>
#include <thread>
#include <set>
#include <string>
#include <vector>

#include "core/osp/ai_providers.hpp"
#include "core/osp/cas_cache.hpp"
#include "core/osp/cas_fixtures.hpp"
#include "core/osp/cas_resolver.hpp"
#include "core/osp/fixtures.hpp"
#include "core/osp/geometry.hpp"
#include "core/osp/structure_check.hpp"
#include "engines/osp/xtb_runner.hpp"
#include "core/osp/discovery.hpp"
#include "engines/osp/research_engines.hpp"
#include "reactions/osp/reaction_db.hpp"
#include "core/osp/inference.hpp"
#include "core/osp/ranking.hpp"
#include "core/osp/route_compare.hpp"
#include "core/osp/worker.hpp"
#include "core/osp/worker_net.hpp"
#include "core/osp/workbench.hpp"
#include "core/rdkit_adapter.hpp"

namespace {

QString money(const osp::TriValue<double>& v) {
    if (!v.known()) return QStringLiteral("unknown");
    return QString::number(*v.value, 'f', 2) + QStringLiteral(" USD");
}
QString energy(const osp::TriValue<double>& v) {
    if (!v.known()) return QStringLiteral("unknown");
    return QString::number(*v.value, 'f', 1) + QStringLiteral(" kJ/mol");
}

QString qstr(std::string_view v) {
    return QString::fromUtf8(v.data(), static_cast<int>(v.size()));
}

// Objective keys understood by osp::parse_objective, with readable labels.
struct ObjectiveChoice {
    const char* key;
    const char* label;
};
constexpr ObjectiveChoice kObjectives[] = {
    {"reagent-cost", "Lowest reagent cost"},
    {"energy", "Lowest energy"},
    {"step-count", "Fewest steps"},
    {"safer-reagents", "Safest reagents"},
};

QComboBox* make_objective_box() {
    auto* box = new QComboBox();
    for (const auto& o : kObjectives)
        box->addItem(QString::fromLatin1(o.label), QString::fromLatin1(o.key));
    return box;
}

osp::Objective objective_of(const QComboBox* box) {
    return osp::parse_objective(box->currentData().toString().toStdString())
        .value_or(osp::Objective::ReagentCost);
}

QTableWidget* make_table(const QStringList& headers) {
    auto* t = new QTableWidget();
    t->setColumnCount(static_cast<int>(headers.size()));
    t->setHorizontalHeaderLabels(headers);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->verticalHeader()->setVisible(false);
    t->horizontalHeader()->setStretchLastSection(true);
    t->setTextElideMode(Qt::ElideNone);
    t->setAlternatingRowColors(true);
    return t;
}

// Size columns to their contents plus a margin: the Windows 11 style pads
// cells beyond what resizeColumnsToContents() measures, which otherwise
// truncates short values such as route ids and addresses.
void fit_columns(QTableWidget* t) {
    t->resizeColumnsToContents();
    for (int c = 0; c + 1 < t->columnCount(); ++c)
        t->setColumnWidth(c, t->columnWidth(c) + 24);
}

QTextEdit* make_readonly_text() {
    auto* t = new QTextEdit();
    t->setReadOnly(true);
    t->setLineWrapMode(QTextEdit::WidgetWidth);
    t->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    return t;
}

QLabel* make_note(const QString& text = QString()) {
    auto* l = new QLabel(text);
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QPalette pal = l->palette();
    pal.setColor(QPalette::WindowText, QColor(90, 90, 90));
    l->setPalette(pal);
    return l;
}

QLabel* make_status(const QString& text = QString()) {
    auto* l = new QLabel(text);
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

QSpinBox* make_index_spin() {
    auto* s = new QSpinBox();
    s->setRange(0, 0);
    return s;
}

// Schematic drawing canvas (no Qt signals/slots, so no MOC needed). Paints
// atoms at compute_layout() positions with bonds, wedges and charges, plus
// atom and bond index numbers used by the Drawing tab controls. This is a
// connectivity schematic, not a chemical 2D depiction.
class MoleculeCanvas : public QWidget {
  public:
    explicit MoleculeCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(320, 240);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    void set_molecule(const osp::Molecule& m) {
        mol_ = m;
        layout_.clear();
        bond_labels_.clear();
        bad_atoms_.clear();
        bad_bonds_.clear();
        update();
    }
    // OSP-UI-02: draw from optimised coordinates (Angstrom) with optional
    // per-bond labels; an empty layout falls back to the drawing layout.
    // OSP-UI-03: atoms (by Atom::index) and bonds (by position) with
    // structure errors are outlined in red.
    void set_highlights(std::set<int> atoms, std::set<int> bonds) {
        bad_atoms_ = std::move(atoms);
        bad_bonds_ = std::move(bonds);
        update();
    }
    void set_optimized(std::vector<osp::Vec2> layout, std::vector<QString> labels) {
        layout_ = std::move(layout);
        bond_labels_ = std::move(labels);
        update();
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), Qt::white);
        p.setPen(QColor(200, 200, 200));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
        if (mol_.atoms.empty()) {
            p.setPen(Qt::darkGray);
            p.drawText(rect(), Qt::AlignCenter,
                       QStringLiteral("No atoms yet - add atoms with the "
                                      "controls on the right."));
            return;
        }
        const bool optimized = layout_.size() == mol_.atoms.size();
        const std::vector<osp::Vec2> layout =
            optimized ? layout_ : osp::compute_layout(mol_);
        if (layout.size() != mol_.atoms.size()) {
            p.drawText(rect(), Qt::AlignCenter,
                       QStringLiteral("Layout unavailable"));
            return;
        }
        double min_x = layout[0].x, max_x = layout[0].x;
        double min_y = layout[0].y, max_y = layout[0].y;
        for (const auto& v : layout) {
            min_x = std::min(min_x, v.x);
            max_x = std::max(max_x, v.x);
            min_y = std::min(min_y, v.y);
            max_y = std::max(max_y, v.y);
        }
        const double pad = 40.0;
        const double w = std::max(1.0, static_cast<double>(width()) - 2.0 * pad);
        const double h = std::max(1.0, static_cast<double>(height()) - 2.0 * pad);
        const double span_x = max_x - min_x;
        const double span_y = max_y - min_y;
        const double sx = span_x > 0.0 ? w / span_x : 1e9;
        const double sy = span_y > 0.0 ? h / span_y : 1e9;
        double scale = std::min(sx, sy);
        if (scale > 1e8) scale = 1.0;
        // Keep small molecules readable: cap pixels per layout unit
        // (optimised layouts are in Angstrom, ~1.5 per bond).
        scale = std::min(scale, optimized ? 75.0 : 120.0);
        const double off_x = pad + (w - span_x * scale) / 2.0;
        const double off_y = pad + (h - span_y * scale) / 2.0;
        auto to_pt = [&](std::size_t i) {
            return QPointF(off_x + (layout[i].x - min_x) * scale,
                           off_y + (layout[i].y - min_y) * scale);
        };
        auto atom_pos = [&](int idx) -> QPointF {
            for (std::size_t i = 0; i < mol_.atoms.size(); ++i)
                if (mol_.atoms[i].index == idx) return to_pt(i);
            return QPointF(pad, pad);
        };
        // Bonds first (under atoms), labelled with their bond index.
        for (std::size_t bi = 0; bi < mol_.bonds.size(); ++bi) {
            const auto& b = mol_.bonds[bi];
            const QPointF a = atom_pos(b.begin);
            const QPointF c = atom_pos(b.end);
            QPointF d = c - a;
            const double len = std::max(1.0, std::hypot(d.x(), d.y()));
            const QPointF n(-d.y() / len, d.x() / len);
            if (bad_bonds_.count(static_cast<int>(bi))) {
                QPen glow(QColor(220, 40, 40, 150));
                glow.setWidth(9);
                glow.setCapStyle(Qt::RoundCap);
                p.setPen(glow);
                p.drawLine(a, c);
            }
            if (b.stereo == osp::BondStereo::Up) {
                QPolygonF tri;
                tri << a << (c + n * 5.0) << (c - n * 5.0);
                p.setBrush(Qt::black);
                p.setPen(Qt::black);
                p.drawPolygon(tri);
            } else if (b.stereo == osp::BondStereo::Down) {
                QPen dash(Qt::black);
                dash.setStyle(Qt::DashLine);
                dash.setWidth(2);
                p.setPen(dash);
                p.drawLine(a, c);
            } else {
                QPen pen(Qt::black);
                pen.setWidth(2);
                p.setPen(pen);
                if (b.order == osp::BondOrder::Double ||
                    b.order == osp::BondOrder::Aromatic) {
                    p.drawLine(a + n * 3.0, c + n * 3.0);
                    if (b.order == osp::BondOrder::Aromatic) {
                        QPen dash(Qt::black);
                        dash.setStyle(Qt::DashLine);
                        p.setPen(dash);
                    }
                    p.drawLine(a - n * 3.0, c - n * 3.0);
                } else if (b.order == osp::BondOrder::Triple) {
                    p.drawLine(a, c);
                    p.drawLine(a + n * 5.0, c + n * 5.0);
                    p.drawLine(a - n * 5.0, c - n * 5.0);
                } else {
                    p.drawLine(a, c);
                }
            }
            const QPointF mid = (a + c) / 2.0;
            p.setPen(QColor(160, 90, 0));
            // Place the label beside the bond; longer labels sit further out.
            const double off = bi < bond_labels_.size() ? 26.0 : 12.0;
            p.drawText(QRectF(mid + n * off - QPointF(40, 8), QSizeF(80, 16)),
                       Qt::AlignCenter,
                       bi < bond_labels_.size()
                           ? QStringLiteral("b%1 %2").arg(bi).arg(bond_labels_[bi])
                           : QStringLiteral("b%1").arg(bi));
            if (b.stereo == osp::BondStereo::E ||
                b.stereo == osp::BondStereo::Z ||
                b.stereo == osp::BondStereo::Either ||
                b.stereo == osp::BondStereo::Unknown) {
                p.setPen(Qt::darkBlue);
                p.drawText(mid - n * 14.0, qstr(osp::to_string(b.stereo)));
            }
        }
        // Atoms on top: hydrogens first and smaller, so heavy atoms stay
        // visible where a 3D shape projects an H onto its carbon.
        std::vector<std::size_t> draw_order(mol_.atoms.size());
        for (std::size_t i = 0; i < draw_order.size(); ++i) draw_order[i] = i;
        std::stable_partition(draw_order.begin(), draw_order.end(),
                              [&](std::size_t i) { return mol_.atoms[i].element == "H"; });
        for (std::size_t i : draw_order) {
            const auto& atom = mol_.atoms[i];
            const QPointF pt = to_pt(i);
            const bool hydrogen = atom.element == "H";
            const double rad = hydrogen ? 9.0 : 14.0;
            const bool bad = bad_atoms_.count(atom.index) > 0;
            if (bad) {
                p.setBrush(Qt::NoBrush);
                QPen ring(QColor(220, 40, 40));
                ring.setWidth(3);
                p.setPen(ring);
                p.drawEllipse(pt, 19, 19);
            }
            p.setBrush(bad ? QColor(255, 205, 205)
                           : atom.is_stereocentre ? QColor(255, 236, 140)
                           : hydrogen             ? QColor(245, 245, 245)
                                                  : QColor(225, 225, 225));
            p.setPen(hydrogen ? QColor(150, 150, 150) : QColor(Qt::black));
            p.drawEllipse(pt, rad, rad);
            p.setPen(Qt::black);
            QString label = QString::fromStdString(atom.element);
            if (atom.formal_charge > 0)
                label += QStringLiteral("+%1").arg(atom.formal_charge);
            else if (atom.formal_charge < 0)
                label += QString::number(atom.formal_charge);
            p.drawText(QRectF(pt.x() - rad, pt.y() - 8, 2 * rad, 16),
                       Qt::AlignCenter, label);
            if (!atom.configuration.empty()) {
                p.setPen(Qt::darkGreen);
                p.drawText(pt + QPointF(15, -10),
                           QString::fromStdString(atom.configuration));
            }
            p.setPen(Qt::darkGray);
            p.drawText(pt + QPointF(15, 14),
                       QStringLiteral("a%1").arg(atom.index));
            p.setPen(Qt::black);
        }
    }

  private:
    osp::Molecule mol_;
    std::vector<osp::Vec2> layout_;
    std::vector<QString> bond_labels_;
    std::set<int> bad_atoms_;
    std::set<int> bad_bonds_;
};

osp::StructureFormat gui_format(const QString& text) {
    if (text == QStringLiteral("MOL")) return osp::StructureFormat::Mol;
    if (text == QStringLiteral("SDF")) return osp::StructureFormat::Sdf;
    return osp::StructureFormat::Smiles;
}

QComboBox* make_format_box() {
    auto* box = new QComboBox();
    for (auto name : {"SMILES", "MOL", "SDF"})
        box->addItem(QString::fromLatin1(name));
    return box;
}

#ifdef OSP_GUI_HAS_QTNETWORK
// Minimal blocking HTTP/1.1 GET for the AI-server health check. Returns
// the status code (0 on connection failure) and fills body/error. Bounded:
// 3 s per phase, 256 KiB body cap.
int http_get(const QString& host, int port, const QString& path,
             QByteArray& body, QString& error) {
    QTcpSocket sock;
    sock.connectToHost(host, static_cast<quint16>(port));
    if (!sock.waitForConnected(3000)) {
        error = sock.errorString();
        return 0;
    }
    const QByteArray req = "GET " + path.toUtf8() + " HTTP/1.1\r\nHost: " +
                           host.toUtf8() + ":" + QByteArray::number(port) +
                           "\r\nConnection: close\r\n\r\n";
    sock.write(req);
    if (!sock.waitForBytesWritten(3000)) {
        error = sock.errorString();
        return 0;
    }
    QByteArray raw;
    while (raw.size() < 256 * 1024) {
        if (!sock.waitForReadyRead(3000)) break;
        raw += sock.readAll();
    }
    const int split = raw.indexOf("\r\n\r\n");
    const QByteArray head = split >= 0 ? raw.left(split) : raw;
    body = split >= 0 ? raw.mid(split + 4) : QByteArray();
    const QList<QByteArray> status = head.split('\n').value(0).split(' ');
    if (status.size() < 2) {
        error = QStringLiteral("no HTTP response");
        return 0;
    }
    return status[1].trimmed().toInt();
}
#endif

#ifdef OSP_GUI_HAS_QTNETWORK
// OSP-AI-01: one HTTPS request for a hosted AI provider (blocking, 30 s
// limit). Returns false with `err` on transport failure; otherwise the HTTP
// status and body (any status, so API error bodies can be shown).
bool ai_http(const osp::AiHttpRequest& r, int& status, QByteArray& body, QString& err) {
    static QNetworkAccessManager* nam = new QNetworkAccessManager();
    const QUrl url(QString::fromStdString(r.url));
    if (url.scheme() == QStringLiteral("https") && !QSslSocket::supportsSsl()) {
        err = QStringLiteral("this build has no TLS support for HTTPS");
        return false;
    }
    QNetworkRequest req(url);
    for (const auto& [k, v] : r.headers)
        req.setRawHeader(QByteArray::fromStdString(k), QByteArray::fromStdString(v));
    req.setTransferTimeout(30000);
    QNetworkReply* reply = r.method == "POST"
                               ? nam->post(req, QByteArray::fromStdString(r.body))
                               : nam->get(req);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    body = reply->readAll();
    const bool transport_ok = status != 0;
    if (!transport_ok) err = reply->errorString();
    reply->deleteLater();
    return transport_ok;
}
#endif

// OSP-AI-01: remembered API keys are encrypted with the Windows login
// (DPAPI, current user only). Elsewhere keys are never stored.
bool can_remember_keys() {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}
QString protect_key(const QString& key) {
#ifdef _WIN32
    const QByteArray plain = key.toUtf8();
    DATA_BLOB in{static_cast<DWORD>(plain.size()),
                 reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"OrganicSynthesisPlanner API key", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    const QByteArray enc(reinterpret_cast<const char*>(out.pbData), static_cast<int>(out.cbData));
    LocalFree(out.pbData);
    return QString::fromLatin1(enc.toBase64());
#else
    (void)key;
    return {};
#endif
}
QString unprotect_key(const QString& stored) {
#ifdef _WIN32
    if (stored.isEmpty()) return {};
    QByteArray enc = QByteArray::fromBase64(stored.toLatin1());
    DATA_BLOB in{static_cast<DWORD>(enc.size()), reinterpret_cast<BYTE*>(enc.data())};
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &out))
        return {};
    const QString key = QString::fromUtf8(reinterpret_cast<const char*>(out.pbData),
                                          static_cast<int>(out.cbData));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return key;
#else
    (void)stored;
    return {};
#endif
}

QString yes_no(bool v) {
    return v ? QStringLiteral("yes") : QStringLiteral("no");
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("OrganicSynthesisPlanner"));
    QCoreApplication::setApplicationName(QStringLiteral("OrganicSynthesisPlanner"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/resources/osp_icon.png")));
    QSettings settings;
    const osp::Dataset ds = osp::make_synthetic_dataset();

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("Organic Synthesis Planner"));

    auto* central = new QWidget();
    auto* centralLayout = new QVBoxLayout(central);
    auto* banner = new QLabel(QStringLiteral(
        "Demo data only: every value comes from synthetic fixtures and is "
        "illustrative - not a chemistry prediction, reaction recommendation "
        "or real catalog price. Offline, CPU-only."));
    banner->setWordWrap(true);
    banner->setStyleSheet(QStringLiteral(
        "QLabel { background: #fff4d6; border: 1px solid #e6c870; "
        "padding: 6px; border-radius: 3px; }"));
    centralLayout->addWidget(banner);
    auto* tabs = new QTabWidget();
    tabs->setDocumentMode(true);
    centralLayout->addWidget(tabs, 1);
    window.setCentralWidget(central);
    QStatusBar* statusBar = window.statusBar();

    // Shared feedback: persistent per-panel label + transient status bar.
    auto report = [statusBar](QLabel* label, const QString& text) {
        label->setText(text);
        statusBar->showMessage(text, 8000);
    };
    // Drawing feedback gets the first structure error prepended (set below).
    std::function<QString()> structure_note = [] { return QString(); };

    // ---------------- workbench + CAS state (shared) ----------------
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
    // transports disabled, no network).
    const osp::LookupTable cas_fixtures =
        osp::make_synthetic_cas_lookup_table();
    const std::string cas_cache_path = osp::cas_cache_default_path();
    std::vector<osp::CasCacheIssue> cas_cache_issues;
    const osp::CasCache cas_cache =
        osp::CasCache::load_file(cas_cache_path, cas_cache_issues);
    const osp::CasResolver cas_resolver(cas_fixtures, cas_cache);
    int cas_corrupt = 0;
    for (const auto& i : cas_cache_issues)
        if (i.field != "file") ++cas_corrupt;

    const osp::TemplateCorpus approved_corpus_gui = osp::make_approved_corpus();
    const osp::Inventory approved_inv_gui = osp::make_approved_inventory();

    // =====================================================================
    // Tab 1: Routes
    // =====================================================================
    auto* routesTab = new QWidget();
    auto* routesLayout = new QVBoxLayout(routesTab);

    auto* routeControls = new QHBoxLayout();
    auto* targetBox = new QComboBox();
    targetBox->setMinimumWidth(200);
    targetBox->setToolTip(QStringLiteral(
        "Approved fixture targets plus workbench molecule ids. Workbench-only "
        "ids are reported as unsupported targets."));
    auto* objectiveBox = make_objective_box();
    auto* saferCheck = new QCheckBox(
        QStringLiteral("Exclude routes with unknown or caution hazards"));
    routeControls->addWidget(new QLabel(QStringLiteral("Target:")));
    routeControls->addWidget(targetBox);
    routeControls->addSpacing(16);
    routeControls->addWidget(new QLabel(QStringLiteral("Rank by:")));
    routeControls->addWidget(objectiveBox);
    routeControls->addSpacing(16);
    routeControls->addWidget(saferCheck);
    routeControls->addStretch();
    routesLayout->addLayout(routeControls);

    auto* routeSummary = make_status();
    routesLayout->addWidget(routeSummary);

    auto* routeSplit = new QSplitter(Qt::Vertical);
    auto* searchBox = new QGroupBox(QStringLiteral("Candidate routes"));
    auto* searchBoxLayout = new QVBoxLayout(searchBox);
    auto* searchTable = make_table(
        {QStringLiteral("Rank"), QStringLiteral("Route"), QStringLiteral("Steps"),
         QStringLiteral("Reagent cost"), QStringLiteral("Reaction energy"),
         QStringLiteral("Batch heat"), QStringLiteral("Safer reagents"),
         QStringLiteral("Evidence")});
    searchBoxLayout->addWidget(searchTable);
    routeSplit->addWidget(searchBox);

    auto* detailBox = new QGroupBox(QStringLiteral("Selected route details"));
    auto* detailBoxLayout = new QVBoxLayout(detailBox);
    auto* searchDetail = make_readonly_text();
    detailBoxLayout->addWidget(searchDetail);
    routeSplit->addWidget(detailBox);

    auto* refBox = new QGroupBox(QStringLiteral(
        "Reference ranking: synthetic dataset routes to mol-target"));
    auto* refLayout = new QVBoxLayout(refBox);
    auto* refTable = make_table(
        {QStringLiteral("Rank"), QStringLiteral("Route"), QStringLiteral("Steps"),
         QStringLiteral("Reagent cost"), QStringLiteral("Reaction energy"),
         QStringLiteral("Hazards")});
    refLayout->addWidget(refTable);
    routeSplit->addWidget(refBox);
    routeSplit->setStretchFactor(0, 2);
    routeSplit->setStretchFactor(1, 3);
    routeSplit->setStretchFactor(2, 1);
    routesLayout->addWidget(routeSplit, 1);

    auto* routeSearchInfo = make_note();
    routesLayout->addWidget(routeSearchInfo);
    tabs->addTab(routesTab, QStringLiteral("Routes"));

    // =====================================================================
    // Tab 2: Molecules
    // =====================================================================
    auto* molTab = new QWidget();
    auto* molLayout = new QHBoxLayout(molTab);
    auto* molSplit = new QSplitter(Qt::Horizontal);
    molLayout->addWidget(molSplit);

    // Left: entries + entry management + selected entry facts.
    auto* molLeft = new QWidget();
    auto* molLeftLayout = new QVBoxLayout(molLeft);
    auto* entriesBox = new QGroupBox(QStringLiteral("Molecules"));
    auto* entriesLayout = new QVBoxLayout(entriesBox);
    auto* entryList = new QListWidget();
    entriesLayout->addWidget(entryList, 1);
    auto* entryBtns = new QHBoxLayout();
    auto* dupBtn = new QPushButton(QStringLiteral("Duplicate"));
    auto* removeBtn = new QPushButton(QStringLiteral("Remove"));
    auto* clearBtn = new QPushButton(QStringLiteral("Remove all"));
    entryBtns->addWidget(dupBtn);
    entryBtns->addWidget(removeBtn);
    entryBtns->addStretch();
    entryBtns->addWidget(clearBtn);
    entriesLayout->addLayout(entryBtns);
    molLeftLayout->addWidget(entriesBox, 1);

    auto* manageBox = new QGroupBox(QStringLiteral("Create and rename"));
    auto* manageForm = new QFormLayout(manageBox);
    auto* newIdEdit = new QLineEdit();
    newIdEdit->setPlaceholderText(QStringLiteral("optional id, e.g. drawing-1"));
    auto* newBtn = new QPushButton(QStringLiteral("Create"));
    auto* newRow = new QHBoxLayout();
    newRow->addWidget(newIdEdit);
    newRow->addWidget(newBtn);
    manageForm->addRow(QStringLiteral("New empty molecule:"), newRow);
    auto* renameEdit = new QLineEdit();
    renameEdit->setPlaceholderText(QStringLiteral("display name"));
    auto* renameBtn = new QPushButton(QStringLiteral("Rename"));
    auto* renameRow = new QHBoxLayout();
    renameRow->addWidget(renameEdit);
    renameRow->addWidget(renameBtn);
    manageForm->addRow(QStringLiteral("Name:"), renameRow);
    auto* reidEdit = new QLineEdit();
    reidEdit->setPlaceholderText(QStringLiteral("unique id"));
    auto* reidBtn = new QPushButton(QStringLiteral("Change ID"));
    auto* reidRow = new QHBoxLayout();
    reidRow->addWidget(reidEdit);
    reidRow->addWidget(reidBtn);
    manageForm->addRow(QStringLiteral("ID:"), reidRow);
    molLeftLayout->addWidget(manageBox);

    auto* factsBox = new QGroupBox(QStringLiteral("Selected molecule"));
    auto* factsForm = new QFormLayout(factsBox);
    auto* factId = make_status();
    auto* factName = make_status();
    auto* factStereo = make_status();
    auto* factSize = make_status();
    auto* factMixture = make_status();
    auto* factSource = make_status();
    auto* factCodec = make_status();
    auto* factCas = make_status();
    factsForm->addRow(QStringLiteral("ID:"), factId);
    factsForm->addRow(QStringLiteral("Name:"), factName);
    factsForm->addRow(QStringLiteral("Stereo:"), factStereo);
    factsForm->addRow(QStringLiteral("Size:"), factSize);
    factsForm->addRow(QStringLiteral("Mixture:"), factMixture);
    factsForm->addRow(QStringLiteral("Source:"), factSource);
    factsForm->addRow(QStringLiteral("Codec:"), factCodec);
    factsForm->addRow(QStringLiteral("CAS:"), factCas);
    auto* factCheck = make_status();
    factsForm->addRow(QStringLiteral("Structure:"), factCheck);
    molLeftLayout->addWidget(factsBox);
    molSplit->addWidget(molLeft);

    // Right: structure input + export/round trip + validation.
    auto* molRight = new QWidget();
    auto* molRightLayout = new QVBoxLayout(molRight);
    auto* inputBox = new QGroupBox(QStringLiteral("Structure input"));
    auto* inputLayout = new QVBoxLayout(inputBox);
    auto* exampleRow = new QHBoxLayout();
    auto* exampleBox = new QComboBox();
    for (const auto& s : osp::fixture_example_smiles())
        exampleBox->addItem(QStringLiteral("SMILES: ") + QString::fromStdString(s),
                            QString::fromStdString(s));
    exampleBox->addItem(QStringLiteral("MOL: ethanol fixture"),
                        QStringLiteral("mol-ethanol"));
    exampleBox->addItem(QStringLiteral("MOL: chiral, specified"),
                        QStringLiteral("mol-chiral-specified"));
    exampleBox->addItem(QStringLiteral("MOL: chiral, unspecified"),
                        QStringLiteral("mol-chiral-unspecified"));
    exampleBox->addItem(QStringLiteral("MOL: mixture"),
                        QStringLiteral("mol-mixture"));
    exampleBox->addItem(QStringLiteral("SDF: two records"),
                        QStringLiteral("sdf-two"));
    auto* loadExBtn = new QPushButton(QStringLiteral("Load example"));
    exampleRow->addWidget(new QLabel(QStringLiteral("Example:")));
    exampleRow->addWidget(exampleBox, 1);
    exampleRow->addWidget(loadExBtn);
    inputLayout->addLayout(exampleRow);
    auto* structEdit = new QTextEdit();
    structEdit->setAcceptRichText(false);
    structEdit->setPlaceholderText(
        QStringLiteral("Paste a SMILES string (one line) or a MOL/SDF block"));
    structEdit->setFont(QFont(QStringLiteral("Consolas")));
    inputLayout->addWidget(structEdit, 1);
    auto* inputRow = new QHBoxLayout();
    auto* formatBox = make_format_box();
    auto* addBtn = new QPushButton(QStringLiteral("Add as new molecule"));
    auto* updateBtn = new QPushButton(QStringLiteral("Replace selected"));
    inputRow->addWidget(new QLabel(QStringLiteral("Format:")));
    inputRow->addWidget(formatBox);
    inputRow->addStretch();
    inputRow->addWidget(addBtn);
    inputRow->addWidget(updateBtn);
    inputLayout->addLayout(inputRow);
    auto* editStatus = make_status();
    inputLayout->addWidget(editStatus);
    molRightLayout->addWidget(inputBox, 1);

    auto* exportBox = new QGroupBox(QStringLiteral("Export and round-trip check"));
    auto* exportLayout = new QVBoxLayout(exportBox);
    auto* exportRow = new QHBoxLayout();
    auto* rtFormatBox = make_format_box();
    auto* encodeBtn = new QPushButton(QStringLiteral("Export selected"));
    auto* rtBtn = new QPushButton(QStringLiteral("Check round trip"));
    rtBtn->setToolTip(QStringLiteral(
        "Encode the selected molecule, decode it again and compare stereo, "
        "mixture, atom and bond facts."));
    exportRow->addWidget(new QLabel(QStringLiteral("Format:")));
    exportRow->addWidget(rtFormatBox);
    exportRow->addStretch();
    exportRow->addWidget(encodeBtn);
    exportRow->addWidget(rtBtn);
    exportLayout->addLayout(exportRow);
    auto* previewEdit = make_readonly_text();
    previewEdit->setFont(QFont(QStringLiteral("Consolas")));
    exportLayout->addWidget(previewEdit, 1);
    auto* rtStatus = make_status();
    exportLayout->addWidget(rtStatus);
    molRightLayout->addWidget(exportBox, 1);

    auto* wbStatus = make_note();
    molRightLayout->addWidget(wbStatus);
    molSplit->addWidget(molRight);
    molSplit->setStretchFactor(0, 2);
    molSplit->setStretchFactor(1, 3);
    tabs->addTab(molTab, QStringLiteral("Molecules"));

    // =====================================================================
    // Tab 3: Drawing
    // =====================================================================
    auto* drawTab = new QWidget();
    auto* drawTabLayout = new QVBoxLayout(drawTab);
    auto* drawTop = new QHBoxLayout();
    auto* drawEntryBox = new QComboBox();
    drawEntryBox->setMinimumWidth(260);
    drawTop->addWidget(new QLabel(QStringLiteral("Molecule:")));
    drawTop->addWidget(drawEntryBox);
    // OSP-ENGINE-05: nothing is recalculated while drawing; "Done" runs the
    // geometry optimisation (xtb when available, else the reference-data
    // estimate) for the finished drawing.
    auto* doneBtn = new QPushButton(QStringLiteral("Done - optimise geometry"));
    doneBtn->setDefault(true);
    doneBtn->setToolTip(QStringLiteral(
        "Press when the drawing is finished: checks the structure, adds hydrogens and "
        "optimises the geometry with xtb (GFN2), or estimates it from reference data if "
        "xtb is not available."));
    auto* confCheck = new QCheckBox(QStringLiteral("Search conformers"));
    confCheck->setChecked(settings.value(QStringLiteral("xtb/conformers"), true).toBool());
    confCheck->setToolTip(QStringLiteral(
        "With xtb: rotate rotatable bonds and vary ring puckers, optimise each start and "
        "keep the lowest-energy shape (other minima stay selectable)."));
    auto* confBox = new QComboBox();
    confBox->setToolTip(QStringLiteral("Conformers found, lowest energy first"));
    confBox->setVisible(false);
    auto* xtbCopyBtn = new QPushButton(QStringLiteral("Copy XYZ"));
    xtbCopyBtn->setEnabled(false);
    xtbCopyBtn->setToolTip(QStringLiteral("Copy the xtb-optimised coordinates (with H) as XYZ"));
    auto* locateXtbBtn = new QPushButton(QStringLiteral("Locate xtb..."));
    locateXtbBtn->setToolTip(QStringLiteral("xtb was not found on PATH or OSP_XTB - choose the "
                                            "xtb executable"));
    drawTop->addWidget(doneBtn);
    drawTop->addWidget(confCheck);
    drawTop->addWidget(confBox);
    drawTop->addWidget(xtbCopyBtn);
    drawTop->addWidget(locateXtbBtn);
    auto* drawNote = make_note();
    drawTop->addWidget(drawNote, 1);
    drawTabLayout->addLayout(drawTop);
    auto* drawSplit = new QSplitter(Qt::Horizontal);
    auto* canvasSplit = new QSplitter(Qt::Vertical);
    auto* canvas = new MoleculeCanvas();
    canvasSplit->addWidget(canvas);
    auto* geoBox = new QGroupBox(QStringLiteral("Optimised geometry"));
    auto* geoLayout = new QVBoxLayout(geoBox);
    auto* geoSummary = make_status();
    geoLayout->addWidget(geoSummary);
    auto* geoTable = make_table({QStringLiteral("Measurement"), QStringLiteral("Value"),
                                 QStringLiteral("Target"), QStringLiteral("Basis")});
    geoLayout->addWidget(geoTable, 1);
    auto* checkBox = new QGroupBox(QStringLiteral("Structure check"));
    auto* checkLayout = new QVBoxLayout(checkBox);
    auto* checkSummary = make_status();
    checkLayout->addWidget(checkSummary);
    auto* checkList = new QListWidget();
    checkList->setWordWrap(true);
    checkList->setToolTip(QStringLiteral(
        "Click a problem to put its atom/bond number into the editing controls."));
    checkLayout->addWidget(checkList, 1);
    canvasSplit->addWidget(checkBox);
    canvasSplit->addWidget(geoBox);
    canvasSplit->setStretchFactor(0, 4);
    canvasSplit->setStretchFactor(1, 1);
    canvasSplit->setStretchFactor(2, 2);
    drawSplit->addWidget(canvasSplit);

    auto* drawPanel = new QWidget();
    auto* drawPanelLayout = new QVBoxLayout(drawPanel);
    auto* atomBox = new QGroupBox(QStringLiteral("Atoms"));
    auto* atomForm = new QFormLayout(atomBox);
    auto* elemBox = new QComboBox();
    for (auto e : {"C", "N", "O", "H", "S", "P", "F", "Cl", "Br", "I", "Na",
                   "*"})
        elemBox->addItem(QString::fromLatin1(e));
    auto* chargeSpin = new QSpinBox();
    chargeSpin->setRange(-3, 3);
    auto* addAtomBtn = new QPushButton(QStringLiteral("Add atom"));
    atomForm->addRow(QStringLiteral("Element:"), elemBox);
    atomForm->addRow(QStringLiteral("Charge:"), chargeSpin);
    atomForm->addRow(QString(), addAtomBtn);
    auto* rmAtomSpin = make_index_spin();
    rmAtomSpin->setPrefix(QStringLiteral("a"));
    auto* rmAtomBtn = new QPushButton(QStringLiteral("Remove atom"));
    auto* rmAtomRow = new QHBoxLayout();
    rmAtomRow->addWidget(rmAtomSpin);
    rmAtomRow->addWidget(rmAtomBtn);
    atomForm->addRow(QStringLiteral("Atom:"), rmAtomRow);
    drawPanelLayout->addWidget(atomBox);

    auto* bondBox = new QGroupBox(QStringLiteral("Bonds"));
    auto* bondForm = new QFormLayout(bondBox);
    auto* beginSpin = make_index_spin();
    beginSpin->setPrefix(QStringLiteral("a"));
    auto* endSpin = make_index_spin();
    endSpin->setPrefix(QStringLiteral("a"));
    auto* bondEnds = new QHBoxLayout();
    bondEnds->addWidget(beginSpin);
    bondEnds->addWidget(new QLabel(QStringLiteral("to")));
    bondEnds->addWidget(endSpin);
    auto* orderBox = new QComboBox();
    for (auto o : {"single", "double", "triple", "aromatic"})
        orderBox->addItem(QString::fromLatin1(o));
    auto* addBondBtn = new QPushButton(QStringLiteral("Add bond"));
    bondForm->addRow(QStringLiteral("Between:"), bondEnds);
    bondForm->addRow(QStringLiteral("Order:"), orderBox);
    bondForm->addRow(QString(), addBondBtn);
    auto* rmBondSpin = make_index_spin();
    rmBondSpin->setPrefix(QStringLiteral("b"));
    auto* rmBondBtn = new QPushButton(QStringLiteral("Remove bond"));
    auto* rmBondRow = new QHBoxLayout();
    rmBondRow->addWidget(rmBondSpin);
    rmBondRow->addWidget(rmBondBtn);
    bondForm->addRow(QStringLiteral("Bond:"), rmBondRow);
    drawPanelLayout->addWidget(bondBox);

    auto* stereoBox = new QGroupBox(QStringLiteral("Stereochemistry"));
    auto* stereoForm = new QFormLayout(stereoBox);
    auto* scAtomSpin = make_index_spin();
    scAtomSpin->setPrefix(QStringLiteral("a"));
    auto* centreCheck = new QCheckBox(QStringLiteral("stereocentre"));
    auto* configBox = new QComboBox();
    configBox->addItem(QStringLiteral("(none)"));
    configBox->addItem(QStringLiteral("@"));
    configBox->addItem(QStringLiteral("@@"));
    auto* atomStereoRow = new QHBoxLayout();
    atomStereoRow->addWidget(scAtomSpin);
    atomStereoRow->addWidget(centreCheck);
    atomStereoRow->addWidget(configBox);
    auto* atomStereoBtn = new QPushButton(QStringLiteral("Apply to atom"));
    stereoForm->addRow(QStringLiteral("Atom:"), atomStereoRow);
    stereoForm->addRow(QString(), atomStereoBtn);
    auto* sbBondSpin = make_index_spin();
    sbBondSpin->setPrefix(QStringLiteral("b"));
    auto* sbStereoBox = new QComboBox();
    for (auto s : {"none", "up", "down", "E", "Z", "either", "unknown"})
        sbStereoBox->addItem(QString::fromLatin1(s));
    auto* bondStereoRow = new QHBoxLayout();
    bondStereoRow->addWidget(sbBondSpin);
    bondStereoRow->addWidget(sbStereoBox);
    auto* bondStereoBtn = new QPushButton(QStringLiteral("Apply to bond"));
    stereoForm->addRow(QStringLiteral("Bond:"), bondStereoRow);
    stereoForm->addRow(QString(), bondStereoBtn);
    drawPanelLayout->addWidget(stereoBox);

    auto* mixBox = new QGroupBox(QStringLiteral("Mixture"));
    auto* mixForm = new QFormLayout(mixBox);
    auto* fragSpin = new QSpinBox();
    fragSpin->setRange(1, 99);
    auto* mixBtn = new QPushButton(QStringLiteral("Mark as mixture"));
    auto* mixRow = new QHBoxLayout();
    mixRow->addWidget(fragSpin);
    mixRow->addWidget(mixBtn);
    mixForm->addRow(QStringLiteral("Fragments:"), mixRow);
    drawPanelLayout->addWidget(mixBox);
    auto* drawStatus = make_status();
    drawPanelLayout->addWidget(drawStatus);
    drawPanelLayout->addStretch();
    drawSplit->addWidget(drawPanel);
    drawSplit->setStretchFactor(0, 3);
    drawSplit->setStretchFactor(1, 1);
    drawTabLayout->addWidget(drawSplit, 1);
    tabs->addTab(drawTab, QStringLiteral("Drawing"));

    // =====================================================================
    // Tab 4: CAS lookup
    // =====================================================================
    auto* casTab = new QWidget();
    auto* casLayout = new QVBoxLayout(casTab);
    casLayout->addWidget(make_note(QStringLiteral(
        "Offline lookup against the built-in synthetic fixtures and the local "
        "cache only (no network). Real substance names are not in the "
        "fixtures - try a fixture CAS number such as 64-17-5 or 7647-14-5, "
        "or a fixture name such as \"Synthetic Solvent Alpha\". When several "
        "candidates match, you must pick one explicitly.")));
    auto* casQueryRow = new QHBoxLayout();
    auto* casQueryEdit = new QLineEdit();
    casQueryEdit->setPlaceholderText(
        QStringLiteral("CAS number or substance name"));
    auto* casLookupBtn = new QPushButton(QStringLiteral("Look up"));
    casLookupBtn->setDefault(true);
    casQueryRow->addWidget(casQueryEdit, 1);
    casQueryRow->addWidget(casLookupBtn);
    casLayout->addLayout(casQueryRow);
    auto* casResultsBox = new QGroupBox(QStringLiteral("Candidates"));
    auto* casResultsLayout = new QVBoxLayout(casResultsBox);
    auto* casResultList = new QListWidget();
    casResultsLayout->addWidget(casResultList);
    casLayout->addWidget(casResultsBox, 1);
    auto* casAttachRow = new QHBoxLayout();
    auto* casTargetLabel = new QLabel();
    auto* casAttachBtn = new QPushButton(QStringLiteral("Attach to molecule"));
    auto* casClearBtn = new QPushButton(QStringLiteral("Remove CAS from molecule"));
    casAttachRow->addWidget(casTargetLabel, 1);
    casAttachRow->addWidget(casAttachBtn);
    casAttachRow->addWidget(casClearBtn);
    casLayout->addLayout(casAttachRow);
    auto* casStatus = make_status();
    casStatus->setText(QStringLiteral(
        "Look up a query, select a candidate, then attach it to the "
        "molecule selected in the Molecules tab."));
    casLayout->addWidget(casStatus);
    auto* casDetailBox = new QGroupBox(QStringLiteral("Lookup details"));
    auto* casDetailLayout = new QVBoxLayout(casDetailBox);
    auto* casDetail = make_note();
    casDetailLayout->addWidget(casDetail);
    casLayout->addWidget(casDetailBox);
    tabs->addTab(casTab, QStringLiteral("CAS lookup"));

    // =====================================================================
    // Tab: Reactions (OSP-RXN-01) - ORD reaction database
    // =====================================================================
    auto* rxnTab = new QWidget();
    auto* rxnLayout = new QVBoxLayout(rxnTab);
    auto* rxnStatusRow = new QHBoxLayout();
    auto* rxnStatus = make_status();
    rxnStatus->setText(QStringLiteral("Loading the reaction database..."));
    auto* rxnOpenBtn = new QPushButton(QStringLiteral("Open database..."));
    rxnStatusRow->addWidget(rxnStatus, 1);
    rxnStatusRow->addWidget(rxnOpenBtn);
    rxnLayout->addLayout(rxnStatusRow);
    auto* rxnModes = new QTabWidget();
    // -- precedents for a target
    auto* rxnTargetPage = new QWidget();
    auto* rxnTargetLayout = new QVBoxLayout(rxnTargetPage);
    auto* rxnTargetRow = new QHBoxLayout();
    auto* rxnTargetBox = new QComboBox();
    rxnTargetBox->setMinimumWidth(300);
    auto* rxnTargetBtn = new QPushButton(QStringLiteral("Find precedents"));
    rxnTargetRow->addWidget(new QLabel(QStringLiteral("Target molecule:")));
    rxnTargetRow->addWidget(rxnTargetBox);
    rxnTargetRow->addWidget(rxnTargetBtn);
    rxnTargetRow->addStretch();
    rxnTargetLayout->addLayout(rxnTargetRow);
    auto* rxnTargetInfo = make_status();
    rxnTargetLayout->addWidget(rxnTargetInfo);
    auto* rxnTransTable = make_table({QStringLiteral("Transformation (consumed -> formed)"),
                                      QStringLiteral("Reactions"), QStringLiteral("Median yield"),
                                      QStringLiteral("Best yield"), QStringLiteral("Score")});
    rxnTransTable->setToolTip(QStringLiteral("Select a transformation to see example reactions"));
    rxnTargetLayout->addWidget(rxnTransTable, 1);
    rxnModes->addTab(rxnTargetPage, QStringLiteral("Precedents for a target"));
    // -- search by functional-group change
    auto* rxnChangePage = new QWidget();
    auto* rxnChangeLayout = new QVBoxLayout(rxnChangePage);
    auto* rxnListsRow = new QHBoxLayout();
    auto make_group_list = [&](const QString& title) {
        auto* box = new QGroupBox(title);
        auto* l = new QVBoxLayout(box);
        auto* list = new QListWidget();
        l->addWidget(list);
        rxnListsRow->addWidget(box);
        return list;
    };
    auto* rxnFormedList = make_group_list(QStringLiteral("Groups formed"));
    auto* rxnConsumedList = make_group_list(QStringLiteral("Groups consumed"));
    auto* rxnProductList = make_group_list(QStringLiteral("Product must contain"));
    rxnChangeLayout->addLayout(rxnListsRow, 1);
    auto* rxnSearchRow = new QHBoxLayout();
    auto* rxnMinYield = new QSpinBox();
    rxnMinYield->setRange(0, 100);
    rxnMinYield->setSuffix(QStringLiteral(" %"));
    rxnMinYield->setToolTip(QStringLiteral("0 = include reactions without a reported yield"));
    auto* rxnSortBox = new QComboBox();
    rxnSortBox->addItem(QStringLiteral("Best yield first"));
    rxnSortBox->addItem(QStringLiteral("Most-reported first"));
    auto* rxnSearchBtn = new QPushButton(QStringLiteral("Search"));
    auto* rxnClearBtn = new QPushButton(QStringLiteral("Clear"));
    rxnSearchRow->addWidget(new QLabel(QStringLiteral("Minimum yield:")));
    rxnSearchRow->addWidget(rxnMinYield);
    rxnSearchRow->addWidget(rxnSortBox);
    rxnSearchRow->addStretch();
    rxnSearchRow->addWidget(rxnClearBtn);
    rxnSearchRow->addWidget(rxnSearchBtn);
    rxnChangeLayout->addLayout(rxnSearchRow);
    rxnModes->addTab(rxnChangePage, QStringLiteral("Search by functional-group change"));
    auto* rxnSplit = new QSplitter(Qt::Vertical);
    rxnSplit->addWidget(rxnModes);
    // -- shared results
    auto* rxnResultsBox = new QGroupBox(QStringLiteral("Reactions"));
    auto* rxnResultsLayout = new QVBoxLayout(rxnResultsBox);
    auto* rxnResultInfo = make_status();
    rxnResultsLayout->addWidget(rxnResultInfo);
    auto* rxnTable = make_table({QStringLiteral("Yield"), QStringLiteral("Reactants"),
                                 QStringLiteral("Product"), QStringLiteral("Agents"),
                                 QStringLiteral("Change"), QStringLiteral("Records"),
                                 QStringLiteral("Temp"), QStringLiteral("Source")});
    rxnResultsLayout->addWidget(rxnTable, 1);
    auto* rxnActionRow = new QHBoxLayout();
    auto* rxnCopyBtn = new QPushButton(QStringLiteral("Copy reaction SMILES"));
    auto* rxnAddBtn = new QPushButton(QStringLiteral("Add reactants to workbench"));
    rxnActionRow->addWidget(rxnCopyBtn);
    rxnActionRow->addWidget(rxnAddBtn);
    rxnActionRow->addStretch();
    rxnResultsLayout->addLayout(rxnActionRow);
    rxnSplit->addWidget(rxnResultsBox);
    rxnSplit->setStretchFactor(0, 2);
    rxnSplit->setStretchFactor(1, 3);
    rxnLayout->addWidget(rxnSplit, 1);
    rxnLayout->addWidget(make_note(QStringLiteral(
        "Reactions from the Open Reaction Database (open-reaction-database/ord-data, CC BY-SA 4.0), "
        "reduced to distinct reactant -> product pairs with their best reported yield. Functional "
        "groups are SMARTS patterns; a change means the main product has more (formed) or fewer "
        "(consumed) matches than the reactants that contribute atoms to it. Literature precedent, "
        "not a guarantee for a new substrate.")));
    tabs->addTab(rxnTab, QStringLiteral("Reactions"));

    // =====================================================================
    // Tab 5: Servers
    // =====================================================================
    auto* serversTab = new QWidget();
    auto* serversLayout = new QVBoxLayout(serversTab);
    serversLayout->addWidget(make_note(QStringLiteral(
        "Remote connections are opt-in: nothing connects until you click Test, Send or "
        "Connect. Addresses and models are remembered in your user settings; API keys only "
        "if you tick Remember (encrypted, Windows), the compute token never.")));

    // ---- AI server: private llama.cpp or a hosted API (OSP-AI-01) ----
    osp::InferenceEndpointConfig ai_cfg;
    (void)osp::load_private_endpoint_config(ai_cfg);  // OSP_INFERENCE_HOST/PORT
    auto* aiBox = new QGroupBox(QStringLiteral("AI server"));
    auto* aiForm = new QFormLayout(aiBox);
    auto* aiProvider = new QComboBox();
    for (const auto& pr : osp::ai_provider_presets())
        aiProvider->addItem(QString::fromStdString(pr.name), QString::fromStdString(pr.id));
    aiForm->addRow(QStringLiteral("Provider:"), aiProvider);
    // Local llama.cpp: host + port.
    auto* aiLocalRow = new QWidget();
    auto* aiAddrRow = new QHBoxLayout(aiLocalRow);
    aiAddrRow->setContentsMargins(0, 0, 0, 0);
    auto* aiHost = new QLineEdit(
        settings.value(QStringLiteral("ai/host"), QString::fromStdString(ai_cfg.host))
            .toString());
    auto* aiPort = new QSpinBox();
    aiPort->setRange(1, 65535);
    aiPort->setValue(settings.value(QStringLiteral("ai/port"), ai_cfg.port).toInt());
    aiAddrRow->addWidget(aiHost, 1);
    aiAddrRow->addWidget(new QLabel(QStringLiteral("Port:")));
    aiAddrRow->addWidget(aiPort);
    aiForm->addRow(QStringLiteral("Host:"), aiLocalRow);
    // Hosted API: base URL, model, key.
    auto* aiBaseUrl = new QLineEdit();
    aiForm->addRow(QStringLiteral("Base URL:"), aiBaseUrl);
    auto* aiModelBox = new QComboBox();
    aiModelBox->setEditable(true);
    aiModelBox->setMinimumWidth(280);
    aiModelBox->setToolTip(QStringLiteral("Type a model id or pick one listed by Test connection"));
    aiForm->addRow(QStringLiteral("Model:"), aiModelBox);
    auto* aiKeyRow = new QWidget();
    auto* aiKeyLayout = new QHBoxLayout(aiKeyRow);
    aiKeyLayout->setContentsMargins(0, 0, 0, 0);
    auto* aiKey = new QLineEdit();
    aiKey->setEchoMode(QLineEdit::Password);
    auto* aiShowKey = new QCheckBox(QStringLiteral("Show"));
    auto* aiRememberKey = new QCheckBox(QStringLiteral("Remember on this computer"));
    aiRememberKey->setEnabled(can_remember_keys());
    aiRememberKey->setToolTip(
        can_remember_keys()
            ? QStringLiteral("Stored encrypted with your Windows login (DPAPI); only your "
                             "account on this computer can read it.")
            : QStringLiteral("Keys are only remembered on Windows (encrypted with the Windows "
                             "login). Use the provider's environment variable instead."));
    aiKeyLayout->addWidget(aiKey, 1);
    aiKeyLayout->addWidget(aiShowKey);
    aiKeyLayout->addWidget(aiRememberKey);
    aiForm->addRow(QStringLiteral("API key:"), aiKeyRow);
    auto* aiHint = make_note();
    aiForm->addRow(QString(), aiHint);
    auto* aiBtnRow = new QHBoxLayout();
    auto* aiTestBtn = new QPushButton(QStringLiteral("Test connection"));
    auto* aiPromptBtn = new QPushButton(QStringLiteral("Send test prompt"));
    aiBtnRow->addWidget(aiTestBtn);
    aiBtnRow->addWidget(aiPromptBtn);
    aiBtnRow->addStretch();
    aiForm->addRow(QString(), aiBtnRow);
    auto* aiState = make_status();
    aiState->setText(QStringLiteral("Not tested."));
    aiForm->addRow(QStringLiteral("Status:"), aiState);
    auto* aiModel = make_status();
    aiForm->addRow(QStringLiteral("Server model:"), aiModel);
    // OSP-COMPUTE-05: AI and computation servers on separate sub-tabs so the
    // computation roster and discovery tables get the full height.
    auto* serverModes = new QTabWidget();
    serversLayout->addWidget(serverModes, 1);
    auto* aiPage = new QWidget();
    auto* aiPageLayout = new QVBoxLayout(aiPage);
    aiPageLayout->addWidget(aiBox);
    aiPageLayout->addStretch();
    serverModes->addTab(aiPage, QStringLiteral("AI server"));

    // ---- Computation server (worker coordinator) ----
    auto* compBox = new QGroupBox(QStringLiteral("Computation server (distributed tasks)"));
    auto* compLayout = new QVBoxLayout(compBox);
    auto* compForm = new QFormLayout();
    auto* compHost = new QLineEdit(
        settings.value(QStringLiteral("compute/host"), QStringLiteral("127.0.0.1"))
            .toString());
    auto* compPort = new QSpinBox();
    compPort->setRange(1, 65535);
    {
        int port = settings.value(QStringLiteral("compute/port"), 7411).toInt();
        if (port == 47000) port = 7411;  // old default before OSP-COMPUTE-05
        compPort->setValue(port);
    }
    // OSP-COMPUTE-05: coordinators heard on the local network (always listening).
    auto* compServers = new QComboBox();
    compServers->setPlaceholderText(QStringLiteral("listening for computation servers..."));
    compServers->setToolTip(QStringLiteral("Coordinators announcing themselves on UDP 47811; choose one to "
                                           "fill in the host and port"));
    compForm->addRow(QStringLiteral("On this network:"), compServers);
    auto* compAddrRow = new QHBoxLayout();
    compAddrRow->addWidget(compHost, 1);
    compAddrRow->addWidget(new QLabel(QStringLiteral("Port:")));
    compAddrRow->addWidget(compPort);
    compForm->addRow(QStringLiteral("Host:"), compAddrRow);
    auto* compToken = new QLineEdit();
    compToken->setEchoMode(QLineEdit::Password);
    compToken->setPlaceholderText(QStringLiteral("join token (loaded automatically when this computer can read it)"));
    auto* compTokenBtn = new QPushButton(QStringLiteral("Token file..."));
    compTokenBtn->setToolTip(QStringLiteral("Read the join token from a file (e.g. the coordinator's "
                                            "worker-token); it is never saved by the app"));
    auto* compTokenRow = new QHBoxLayout();
    compTokenRow->addWidget(compToken, 1);
    compTokenRow->addWidget(compTokenBtn);
    compForm->addRow(QStringLiteral("Token:"), compTokenRow);
    auto* compTokenNote = make_note();
    compForm->addRow(QString(), compTokenNote);
    auto* compId = new QLineEdit(
        settings.value(QStringLiteral("compute/client_id"),
                       QStringLiteral("osp-gui@") + QSysInfo::machineHostName())
            .toString());
    compForm->addRow(QStringLiteral("This client's ID:"), compId);
    auto* compBtnRow = new QHBoxLayout();
    auto* compConnectBtn = new QPushButton(QStringLiteral("Connect"));
    auto* compDisconnectBtn = new QPushButton(QStringLiteral("Disconnect"));
    compDisconnectBtn->setEnabled(false);
    auto* compAuto = new QCheckBox(QStringLiteral("Refresh every 5 s"));
    compAuto->setChecked(true);
    compBtnRow->addWidget(compConnectBtn);
    compBtnRow->addWidget(compDisconnectBtn);
    compBtnRow->addWidget(compAuto);
    compBtnRow->addStretch();
    compForm->addRow(QString(), compBtnRow);
    compLayout->addLayout(compForm);
    auto* compState = make_status();
    compState->setText(QStringLiteral("Not connected."));
    compLayout->addWidget(compState);
    auto* clientsTable = make_table(
        {QStringLiteral("Client ID"), QStringLiteral("Address"),
         QStringLiteral("Role"), QStringLiteral("Last seen"),
         QStringLiteral("Active jobs"), QStringLiteral("Results"),
         QStringLiteral("Messages"), QStringLiteral("CUDA"), QStringLiteral("Engines")});
    clientsTable->setMinimumHeight(130);
    compLayout->addWidget(clientsTable, 1);
    // OSP-COMPUTE-07: the runner pool - share of divided work per runner,
    // from measured speed (or the startup benchmark until measured).
    auto* poolBox = new QGroupBox(QStringLiteral("Runner pool"));
    poolBox->setToolTip(QStringLiteral(
        "Active runners. Divided jobs are split in proportion to each runner's speed: measured items "
        "per minute once it has finished work, else its startup benchmark. Idle runners take over "
        "queued parts of slower ones."));
    auto* poolLayout = new QVBoxLayout(poolBox);
    auto* poolTable = make_table({QStringLiteral("Runner"), QStringLiteral("Share"),
                                  QStringLiteral("Speed"), QStringLiteral("Based on"),
                                  QStringLiteral("Slots"), QStringLiteral("Per item"),
                                  QStringLiteral("Done"), QStringLiteral("Queued"),
                                  QStringLiteral("Running")});
    poolTable->setMinimumHeight(110);
    poolLayout->addWidget(poolTable);
    compLayout->addWidget(poolBox, 1);
    // OSP-COMPUTE-05: runners heard on the local network (the coordinator
    // listens for their announcements), joined or not, with CUDA marked.
    auto* discBox = new QGroupBox(QStringLiteral("Discovered on this network"));
    auto* discLayout = new QVBoxLayout(discBox);
    auto* discTable = make_table({QStringLiteral("Runner"), QStringLiteral("Address"),
                                  QStringLiteral("CUDA"), QStringLiteral("CPUs"),
                                  QStringLiteral("Engines"), QStringLiteral("System"),
                                  QStringLiteral("Status"), QStringLiteral("Last seen")});
    discTable->setMinimumHeight(100);
    discLayout->addWidget(discTable);
    auto* discNote = make_note(QStringLiteral(
        "Filled by a coordinator started with --announce. Runners (osp_cli --runner, or the "
        "Docker image in docker/runner) announce themselves on UDP 47811 and join automatically "
        "when they have the token."));
    discNote->setVisible(false);  // shown as the box tooltip instead (saves vertical space)
    discBox->setToolTip(discNote->text());
    compLayout->addWidget(discBox, 1);
    // OSP-COMPUTE-06: pairing - join requests (Accept/Reject), one-time PIN,
    // paired runners (Revoke).
    auto* pairBox = new QGroupBox(QStringLiteral("Join requests and paired runners"));
    auto* pairLayout = new QHBoxLayout(pairBox);
    auto* pendingCol = new QVBoxLayout();
    auto* pendingTable = make_table({QStringLiteral("Code"), QStringLiteral("Runner"),
                                     QStringLiteral("Address"), QStringLiteral("CUDA"),
                                     QStringLiteral("Waiting")});
    pendingTable->setMinimumHeight(80);
    pendingCol->addWidget(pendingTable, 1);
    auto* pendingBtns = new QHBoxLayout();
    auto* acceptBtn = new QPushButton(QStringLiteral("Accept"));
    acceptBtn->setToolTip(QStringLiteral("Check that the code matches the one the runner prints, then "
                                         "accept: the runner gets its own token"));
    auto* rejectBtn = new QPushButton(QStringLiteral("Reject"));
    auto* addRunnerBtn = new QPushButton(QStringLiteral("Add runner (PIN)..."));
    addRunnerBtn->setToolTip(QStringLiteral("One-time 6-digit PIN for a new runner: osp_cli --runner --pair <PIN> "
                                            "or Docker -e OSP_PAIR_CODE=<PIN>"));
    pendingBtns->addWidget(acceptBtn);
    pendingBtns->addWidget(rejectBtn);
    pendingBtns->addStretch();
    pendingBtns->addWidget(addRunnerBtn);
    pendingCol->addLayout(pendingBtns);
    pairLayout->addLayout(pendingCol, 3);
    auto* pairedCol = new QVBoxLayout();
    auto* pairedTable = make_table({QStringLiteral("Paired runner"), QStringLiteral("Since")});
    pairedTable->setMinimumHeight(80);
    pairedCol->addWidget(pairedTable, 1);
    auto* revokeBtn = new QPushButton(QStringLiteral("Revoke"));
    revokeBtn->setToolTip(QStringLiteral("Withdraw the selected runner's own token (it must pair again)"));
    auto* revokeRow = new QHBoxLayout();
    revokeRow->addStretch();
    revokeRow->addWidget(revokeBtn);
    pairedCol->addLayout(revokeRow);
    pairLayout->addLayout(pairedCol, 2);
    compLayout->addWidget(pairBox, 1);
    auto* findServersBtn = new QPushButton(QStringLiteral("Find servers"));
    findServersBtn->setToolTip(QStringLiteral(
        "Listen for coordinator beacons on the local network for a few seconds and fill in "
        "the host and port"));
    compBtnRow->insertWidget(compBtnRow->count() - 1, findServersBtn);

    // OSP-UI-02: distributed jobs - submit with the request inline (needs a
    // coordinator started with --payload-transfer) and watch who runs them.
    auto* jobsBox = new QGroupBox(QStringLiteral("Jobs"));
    auto* jobsLayout = new QVBoxLayout(jobsBox);
    auto* submitRow = new QHBoxLayout();
    auto* jobEngine = new QComboBox();
    for (auto e : {"xtb", "tblite", "cp2k", "psi4", "pyscf"}) jobEngine->addItem(QString::fromLatin1(e));
    auto* jobMethod = new QLineEdit(QStringLiteral("gfn2"));
    // OSP-COMPUTE-08: a sensible method when the engine changes.
    QObject::connect(jobEngine, &QComboBox::currentTextChanged, jobMethod, [jobMethod](const QString& e) {
        const QString m = jobMethod->text().trimmed().toLower();
        if (e == QStringLiteral("pyscf") && (m.isEmpty() || m.startsWith(QStringLiteral("gfn"))))
            jobMethod->setText(QStringLiteral("B3LYP/def2-SVP"));
        else if ((e == QStringLiteral("xtb") || e == QStringLiteral("tblite")) && !m.startsWith(QStringLiteral("gfn")))
            jobMethod->setText(QStringLiteral("gfn2"));
    });
    jobMethod->setToolTip(QStringLiteral(
        "xtb/tblite: gfn1 or gfn2. pyscf: <method>/<basis>[/d3bj|d4], e.g. B3LYP/def2-SVP, "
        "PBE0/def2-TZVP/d3bj, HF/cc-pVDZ, MP2/cc-pVDZ, CCSD/cc-pVDZ."));
    auto* jobSpecies = new QLineEdit(QStringLiteral("bench-h2o"));
    {
        QString ids;
        for (const auto& sp : osp::species_with_geometry())
            ids += (ids.isEmpty() ? QString() : QStringLiteral(", ")) + QString::fromStdString(sp);
        jobSpecies->setToolTip(QStringLiteral(
            "Comma-separated allowlisted species ids. Workers running real xtb have "
            "reference geometries for: %1").arg(ids));
    }
    auto* jobSubmitBtn = new QPushButton(QStringLiteral("Submit job"));
    jobSubmitBtn->setEnabled(false);
    submitRow->addWidget(new QLabel(QStringLiteral("Engine:")));
    submitRow->addWidget(jobEngine);
    submitRow->addWidget(new QLabel(QStringLiteral("Method:")));
    submitRow->addWidget(jobMethod);
    submitRow->addWidget(new QLabel(QStringLiteral("Species:")));
    submitRow->addWidget(jobSpecies, 1);
    auto* jobDivide = new QCheckBox(QStringLiteral("Divide across pool"));
    jobDivide->setChecked(true);
    jobDivide->setToolTip(QStringLiteral("Split the species list across the runner pool in proportion to "
                                         "each runner's speed (up to 64 species; parts of at most 8)"));
    submitRow->addWidget(jobDivide);
    submitRow->addWidget(jobSubmitBtn);
    jobsLayout->addLayout(submitRow);
    auto* jobStatus = make_status();
    jobsLayout->addWidget(jobStatus);
    auto* jobsTable = make_table({QStringLiteral("Job"), QStringLiteral("State"),
                                  QStringLiteral("Worker"), QStringLiteral("Result")});
    jobsLayout->addWidget(jobsTable, 1);
    compLayout->addWidget(jobsBox, 1);
    compLayout->addWidget(make_note(QStringLiteral(
        "Coordinator: deploy\\windows\\install-compute-server.ps1 (or osp_cli --worker-serve 0.0.0.0 7411 "
        "--payload-transfer --announce --token-file <file>). Runners: osp_cli --runner --token-file <file>, "
        "the Docker image in docker/runner, or deploy\\windows\\install-runner.ps1 - they find the coordinator "
        "on the local network. No TLS - use a trusted network or a tunnel. See docs/RUNNER-DOCKER.md.")));
    // The page scrolls rather than squeezing its tables on small screens.
    clientsTable->setMinimumHeight(120);
    discTable->setMinimumHeight(120);
    poolTable->setMinimumHeight(110);
    auto* compScroll = new QScrollArea();
    compScroll->setWidgetResizable(true);
    compScroll->setFrameShape(QFrame::NoFrame);
    compScroll->setWidget(compBox);
    compBox->setMinimumHeight(960);
    serverModes->addTab(compScroll, QStringLiteral("Computation server"));
    tabs->addTab(serversTab, QStringLiteral("Servers"));

    // =====================================================================
    // Tab 6: About
    // =====================================================================
    auto* aboutTab = new QWidget();
    auto* aboutLayout = new QVBoxLayout(aboutTab);
    auto* aboutText = make_readonly_text();
    {
        QString cache_line =
            QStringLiteral("%1 (%2 records)")
                .arg(QString::fromStdString(cas_cache_path),
                     QString::number(cas_cache.size()));
        if (cas_corrupt > 0)
            cache_line += QStringLiteral(", %1 corrupt lines skipped")
                              .arg(cas_corrupt);
        QString html;
        html += QStringLiteral("<h3>Organic Synthesis Planner</h3>");
        html += QStringLiteral(
            "<p>Local-first route comparison over synthetic demo fixtures. "
            "Offline and CPU-only; no network transports are enabled.</p>");
        html += QStringLiteral("<table cellpadding='4'>");
        auto row = [&html](const QString& k, const QString& v) {
            html += QStringLiteral("<tr><td valign='top'><b>%1</b></td>"
                                   "<td>%2</td></tr>")
                        .arg(k, v.toHtmlEscaped());
        };
        row(QStringLiteral("Dataset"), QString::fromStdString(ds.name));
        row(QStringLiteral("Dataset provenance"),
            QString::fromStdString(ds.provenance));
        row(QStringLiteral("Approved route search"),
            qstr(osp::approved_route_provenance()));
        row(QStringLiteral("RDKit"), rdkit_note);
        row(QStringLiteral("Active codec"),
            QString::fromStdString(wb.codec_provenance()));
        row(QStringLiteral("CAS cache"), cache_line);
        row(QStringLiteral("Network"), QStringLiteral("offline (transports disabled)"));
        row(QStringLiteral("Workbench starters"),
            qstr(osp::synthetic_workbench_provenance()));
        html += QStringLiteral("</table>");
        aboutText->setHtml(html);
    }
    aboutLayout->addWidget(aboutText);
    tabs->addTab(aboutTab, QStringLiteral("About"));

    // =====================================================================
    // Behaviour
    // =====================================================================
    auto selected_index = [&]() -> int { return entryList->currentRow(); };
    auto selected_label = [&]() -> QString {
        const int sel = selected_index();
        if (sel < 0 || static_cast<std::size_t>(sel) >= wb.entries().size())
            return QString();
        const auto& m = wb.entries()[static_cast<std::size_t>(sel)].molecule;
        return QStringLiteral("%1 (%2)").arg(QString::fromStdString(m.id),
                                             QString::fromStdString(m.name));
    };

    // ---- routes ----
    auto last_search = std::make_shared<osp::RouteComparison>();

    auto refresh_reference = [&] {
        osp::RankingRequest req;
        req.primary = objective_of(objectiveBox);
        req.prefer_safer_reagents = saferCheck->isChecked();
        const osp::RankingResult res = osp::rank_routes(ds, "mol-target", req);
        refTable->clearContents();
        refTable->setRowCount(static_cast<int>(res.ranked.size()));
        int rank = 0;
        for (const auto& r : res.ranked) {
            QString hazard;
            if (r.facts.any_caution_hazard)
                hazard += QStringLiteral("caution-flagged reagent; ");
            if (r.facts.unknown_hazard_reagents > 0)
                hazard += QStringLiteral("%1 reagent(s) with unknown hazard")
                              .arg(r.facts.unknown_hazard_reagents);
            if (hazard.isEmpty()) hazard = QStringLiteral("all screened safer");
            const int row = rank++;
            refTable->setItem(row, 0, new QTableWidgetItem(QString::number(row + 1)));
            refTable->setItem(row, 1, new QTableWidgetItem(
                QStringLiteral("%1 [%2]").arg(r.route_name.c_str(), r.route_id.c_str())));
            refTable->setItem(row, 2, new QTableWidgetItem(QString::number(r.facts.step_count)));
            refTable->setItem(row, 3, new QTableWidgetItem(money(r.facts.total_cost_usd)));
            refTable->setItem(row, 4, new QTableWidgetItem(energy(r.facts.total_energy_kj)));
            refTable->setItem(row, 5, new QTableWidgetItem(hazard));
        }
        if (res.ranked.empty()) {
            refTable->setRowCount(1);
            refTable->setItem(0, 1, new QTableWidgetItem(
                res.empty_reason == osp::NoRouteReason::FilteredOut
                    ? QStringLiteral("No eligible routes (hazard filter)")
                    : QStringLiteral("No routes for this target")));
        }
        fit_columns(refTable);
    };

    auto refresh_search_targets = [&] {
        const QString keep = targetBox->currentText();
        targetBox->blockSignals(true);
        targetBox->clear();
        for (const auto& m : ds.molecules)
            targetBox->addItem(QString::fromStdString(m.id));
        for (const auto& e : wb.entries()) {
            const QString id = QString::fromStdString(e.molecule.id);
            if (targetBox->findText(id) < 0) targetBox->addItem(id);
        }
        int restore = targetBox->findText(keep);
        if (restore < 0) restore = targetBox->findText(QStringLiteral("mol-target"));
        if (restore < 0 && targetBox->count() > 0) restore = 0;
        if (restore >= 0) targetBox->setCurrentIndex(restore);
        targetBox->blockSignals(false);
        return targetBox->currentText() != keep;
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
                    ? QStringLiteral("No eligible routes (the hazard filter removed %1).")
                          .arg(rep.filtered_out_count)
                    : QStringLiteral("No candidate routes for this target.");
            msg += QStringLiteral("\n\nProvenance: %1")
                       .arg(QString::fromStdString(last_search->provenance));
            searchDetail->setPlainText(msg);
            return;
        }
        if (row < 0 ||
            static_cast<std::size_t>(row) >= last_search->compared.size())
            row = 0;
        const auto& cr =
            last_search->compared[static_cast<std::size_t>(row)];
        std::string text = osp::format_compared_route(ds, cr) + "\n\n";
        text += "Heat: " + osp::format_thermal(cr.thermal) + "\n";
        text += "Accounting: " + osp::format_accounting(cr.accounting) + "\n";
        text += "Material: " + osp::format_material(cr.accounting.material) + "\n";
        text += "Scaled cost: " + osp::format_scaled_cost(cr.accounting.costs) + "\n";
        text += "Utilities: " + osp::format_utility(cr.accounting.utility) + "\n";
        text += "Safer reagents: " + cr.safer_detail + "\n";
        text += "Evidence: " + cr.evidence_note + "\n\nSteps\n";
        for (const auto& s : cr.route.steps)
            text += "  depth " + std::to_string(s.depth) + ": " + s.template_name +
                    " [" + s.template_id + "], scope " + s.scope + ", review " +
                    s.review_ref + "\n";
        if (!cr.inventory_lines.empty()) text += "\nStock\n";
        for (const auto& line : cr.inventory_lines)
            text += "  " + osp::format_inventory_line(line) + "\n";
        for (const auto& u : cr.route.unresolved)
            text += "UNRESOLVED " + u.molecule_id + " (" +
                    std::string(osp::to_string(u.reason)) + ")\n";
        text += "\nConfidence: " +
                std::string(osp::to_string(cr.uncertainty.overall)) + "\n";
        for (const auto& note : cr.uncertainty.notes)
            text += "  uncertainty: " + note + "\n";
        text += "\nStep evidence: complete=" +
                std::string(osp::step_evidence_complete(cr.step_evidence)
                                ? "yes"
                                : "no") +
                ", unknowns=" + std::to_string(cr.step_evidence.unknown_fields) +
                ", unsupported=" +
                std::to_string(cr.step_evidence.unsupported_count) +
                ", false positives=" +
                std::to_string(cr.step_evidence.false_positive_count) + "\n";
        for (const auto& p : cr.step_evidence.steps) {
            text += "  groups: " + osp::format_group_check(p.groups) + "\n";
            text += "  conditions: " + osp::format_conditions(p.conditions) + "\n";
            text += "  byproducts: " + osp::format_byproducts(p.byproducts) + "\n";
            text += "  separation: " + osp::format_separation(p.separation) + "\n";
        }
        for (const auto& note : cr.step_evidence.notes)
            text += "  note: " + note + "\n";
        searchDetail->setPlainText(QString::fromStdString(text));
    };

    auto refresh_search_results = [&] {
        const std::string target = targetBox->currentText().toStdString();
        osp::SearchOptions opt;
        opt.primary = objective_of(objectiveBox);
        opt.prefer_safer_reagents = saferCheck->isChecked();
        *last_search = osp::compare_routes(target, osp::SearchBounds{}, opt);
        const auto& rep = last_search->search;
        routeSearchInfo->setText(
            QStringLiteral("Support: %1  |  Search: %2 expansions, %3 templates "
                           "considered, bounds reached: %4")
                .arg(QString::fromStdString(osp::support_detail(
                         ds, approved_corpus_gui, approved_inv_gui, target)))
                .arg(rep.expansions_used)
                .arg(rep.templates_considered)
                .arg(yes_no(rep.bounds_hit)));
        searchTable->clearContents();
        if (last_search->abstention.abstained) {
            searchTable->setRowCount(1);
            searchTable->setItem(0, 1, new QTableWidgetItem(QStringLiteral(
                                           "No result - see details below")));
            routeSummary->setText(
                QStringLiteral("<b>Not searched:</b> %1")
                    .arg(QString::fromStdString(osp::format_abstention(
                                                    last_search->abstention))
                             .toHtmlEscaped()));
            show_search_row(-1);
            return;
        }
        if (last_search->compared.empty()) {
            searchTable->setRowCount(1);
            searchTable->setItem(
                0, 1,
                new QTableWidgetItem(
                    rep.empty_reason == osp::NoRouteReason::FilteredOut
                        ? QStringLiteral("No eligible routes (hazard filter)")
                        : QStringLiteral("No routes for this target")));
            routeSummary->setText(QStringLiteral("<b>No candidate routes.</b>"));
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
                row, 1, new QTableWidgetItem(QString::fromStdString(cr.route.id)));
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
                new QTableWidgetItem(cr.safer_eligible
                                         ? QStringLiteral("eligible")
                                         : QStringLiteral("not eligible")));
            searchTable->setItem(
                row, 7,
                new QTableWidgetItem(cr.evidence_complete
                                         ? QStringLiteral("complete")
                                         : QStringLiteral("incomplete")));
        }
        fit_columns(searchTable);
        QString summary = QStringLiteral("<b>%1 candidate route(s)</b> for %2")
                              .arg(last_search->compared.size())
                              .arg(targetBox->currentText().toHtmlEscaped());
        if (rep.ties_present)
            summary += QStringLiteral("; ties ordered by route id");
        if (rep.filtered_out_count > 0)
            summary += QStringLiteral("; %1 route(s) excluded by the hazard filter")
                           .arg(rep.filtered_out_count);
        summary += QStringLiteral(". Select a row to see its details.");
        routeSummary->setText(summary);
        searchTable->selectRow(0);
        show_search_row(0);
    };

    auto refresh_routes = [&] {
        refresh_reference();
        refresh_search_results();
    };

    QObject::connect(targetBox, &QComboBox::currentTextChanged,
                     [&](const QString&) { refresh_search_results(); });
    QObject::connect(objectiveBox, &QComboBox::currentIndexChanged,
                     [&](int) { refresh_routes(); });
    QObject::connect(saferCheck, &QCheckBox::toggled,
                     [&](bool) { refresh_routes(); });
    QObject::connect(searchTable, &QTableWidget::cellClicked,
                     [&](int row, int) { show_search_row(row); });

    // ---- workbench ----
    auto update_index_ranges = [&](const osp::Molecule& m) {
        int max_atom = 0;
        for (const auto& a : m.atoms) max_atom = std::max(max_atom, a.index);
        for (QSpinBox* s : {rmAtomSpin, beginSpin, endSpin, scAtomSpin})
            s->setRange(0, max_atom);
        const int max_bond =
            m.bonds.empty() ? 0 : static_cast<int>(m.bonds.size()) - 1;
        for (QSpinBox* s : {rmBondSpin, sbBondSpin}) s->setRange(0, max_bond);
        const bool has_atoms = !m.atoms.empty();
        const bool has_bonds = !m.bonds.empty();
        rmAtomBtn->setEnabled(has_atoms);
        addBondBtn->setEnabled(m.atoms.size() >= 2);
        atomStereoBtn->setEnabled(has_atoms);
        rmBondBtn->setEnabled(has_bonds);
        bondStereoBtn->setEnabled(has_bonds);
    };

    // OSP-UI-03: automatic structure check for the selected molecule. Keeps
    // the last result so drawing actions can name a new problem directly.
    auto last_check = std::make_shared<osp::StructureCheck>();
    auto apply_check = [&](const osp::Molecule& m) {
        *last_check = osp::check_structure(m);
        const osp::StructureCheck& c = *last_check;
        checkList->clear();
        std::set<int> atoms, bonds;
        for (const auto& i : c.issues) {
            if (i.severity == osp::CheckSeverity::Error) {
                if (i.atom >= 0) atoms.insert(i.atom);
                if (i.bond >= 0) bonds.insert(i.bond);
            }
            const QString prefix =
                i.severity == osp::CheckSeverity::Error     ? QStringLiteral("Error")
                : i.severity == osp::CheckSeverity::Warning ? QStringLiteral("Warning")
                                                            : QStringLiteral("Note");
            auto* item = new QListWidgetItem(
                QStringLiteral("%1 - %2").arg(prefix, QString::fromStdString(i.message)));
            item->setData(Qt::UserRole, i.atom);
            item->setData(Qt::UserRole + 1, i.bond);
            if (i.severity == osp::CheckSeverity::Error)
                item->setForeground(QColor(180, 20, 20));
            else if (i.severity == osp::CheckSeverity::Warning)
                item->setForeground(QColor(150, 90, 0));
            else
                item->setForeground(QColor(90, 90, 90));
            checkList->addItem(item);
        }
        canvas->set_highlights(atoms, bonds);
        QString summary;
        if (m.atoms.empty())
            summary = QStringLiteral("Nothing to check yet.");
        else if (c.errors > 0)
            summary = QStringLiteral("<span style='color:#b41414'><b>%1 error(s)</b></span>, "
                                     "%2 warning(s) - problem atoms and bonds are outlined in "
                                     "red.").arg(c.errors).arg(c.warnings);
        else if (c.warnings > 0)
            summary = QStringLiteral("<span style='color:#966400'><b>No errors</b></span>, "
                                     "%1 warning(s); %2 implicit H assumed.")
                          .arg(c.warnings).arg(c.implicit_hydrogens);
        else
            summary = QStringLiteral("<span style='color:#1a7f37'><b>All bonds OK</b></span> - "
                                     "every atom has a valid number of bonds; %1 implicit H "
                                     "assumed.").arg(c.implicit_hydrogens);
        checkSummary->setText(summary);
        factCheck->setText(m.atoms.empty() ? QStringLiteral("-")
                           : c.errors > 0
                               ? QStringLiteral("%1 error(s) - see the Drawing tab").arg(c.errors)
                               : QStringLiteral("OK (%1 implicit H)").arg(c.implicit_hydrogens));
    };
    structure_note = [&]() -> QString {
        for (const auto& i : last_check->issues)
            if (i.severity == osp::CheckSeverity::Error)
                return QStringLiteral("Structure error: %1\n").arg(QString::fromStdString(i.message));
        return QString();
    };
    QObject::connect(checkList, &QListWidget::itemClicked, [&](QListWidgetItem* item) {
        const int atom = item->data(Qt::UserRole).toInt();
        const int bond = item->data(Qt::UserRole + 1).toInt();
        if (atom >= 0) {
            rmAtomSpin->setValue(atom);
            scAtomSpin->setValue(atom);
            beginSpin->setValue(atom);
        }
        if (bond >= 0) {
            rmBondSpin->setValue(bond);
            sbBondSpin->setValue(bond);
        }
    });

    // OSP-ENGINE-02: xtb results per molecule id, valid while the drawing is
    // unchanged (signature of atoms, charges and bonds).
    osp::XtbRunnerOptions gui_xtb;
    gui_xtb.xtb_path =
        osp::locate_xtb(settings.value(QStringLiteral("xtb/path")).toString().toStdString())
            .value_or(osp::locate_xtb().value_or(""));
    gui_xtb.scratch_root = osp::default_xtb_scratch_root();
    gui_xtb.threads = std::max(1u, std::thread::hardware_concurrency() / 2);
    gui_xtb.timeout_ms = 300000;
    struct XtbEntry {
        std::string signature;
        osp::XtbOptResult result;             // xtb shape on display (when ok)
        std::vector<osp::XtbConformer> conformers;  // conformer search (may be empty)
        std::string search_detail;
        int chosen{0};
        bool estimate{false};                 // xtb unavailable/failed: estimate below
        osp::GeometryResult est;              // reference-data estimate
        std::string note;                     // why xtb was not used / failed
    };
    std::map<std::string, XtbEntry> xtb_results;
    auto xtb_future = std::make_shared<std::future<XtbEntry>>();
    struct XtbJob {
        std::string id, signature;
    };
    auto xtb_job = std::make_shared<XtbJob>();
    auto signature = [](const osp::Molecule& m) {
        std::string s;
        for (const auto& a : m.atoms)
            s += a.element + "#" + std::to_string(a.index) + "#" + std::to_string(a.formal_charge) + ";";
        s += "|";
        for (const auto& b : m.bonds)
            s += std::to_string(b.begin) + "-" + std::to_string(b.end) + ":" +
                 std::to_string(static_cast<int>(b.order)) + ";";
        return s;
    };
    auto update_xtb_button = [&] { locateXtbBtn->setVisible(gui_xtb.xtb_path.empty()); };
    update_xtb_button();
    const osp::XtbOptResult* shown_xtb = nullptr;

    // OSP-UI-02: automatic geometry optimisation for the selected molecule.
    auto apply_geometry = [&](const osp::Molecule& m) {
        geoTable->setRowCount(0);
        shown_xtb = nullptr;
        const osp::GeometryResult* shown_est = nullptr;
        const auto xit = xtb_results.find(m.id);
        const bool fresh = xit != xtb_results.end() && xit->second.signature == signature(m);
        const bool stale = xit != xtb_results.end() && !fresh;
        const bool running_this = xtb_future->valid() && xtb_job->id == m.id;
        if (fresh && xit->second.result.ok)
            shown_xtb = &xit->second.result;
        else if (fresh && xit->second.estimate && xit->second.est.ok)
            shown_est = &xit->second.est;
        xtbCopyBtn->setEnabled(shown_xtb != nullptr);
        confBox->blockSignals(true);
        confBox->clear();
        if (shown_xtb && xit->second.conformers.size() > 1) {
            for (std::size_t k = 0; k < xit->second.conformers.size(); ++k) {
                const auto& c = xit->second.conformers[k];
                confBox->addItem(QStringLiteral("#%1  %2 kJ/mol  (%3%)")
                                     .arg(k + 1)
                                     .arg(c.relative_kj, 0, 'f', 1)
                                     .arg(c.population * 100.0, 0, 'f', 1));
            }
            confBox->setCurrentIndex(xit->second.chosen);
        }
        confBox->setVisible(confBox->count() > 1);
        confBox->blockSignals(false);
        if (!shown_xtb && !shown_est) {
            // Still drawing: plain schematic, nothing recalculated.
            drawNote->setText(QStringLiteral("Drawing layout (connectivity only). Atoms a0, "
                                             "a1...; bonds b0, b1..."));
            geoTable->setHorizontalHeaderLabels({QStringLiteral("Measurement"),
                                                 QStringLiteral("Value"),
                                                 QStringLiteral("Reference value"),
                                                 QStringLiteral("Basis")});
            QString text;
            if (m.atoms.empty())
                text = QStringLiteral("Add atoms and bonds, then press <b>Done</b>.");
            else if (running_this)
                text = QStringLiteral("<b>Optimising the geometry...</b>");
            else if (stale)
                text = QStringLiteral("Edited since the last optimisation - press <b>Done</b> "
                                      "to optimise again.");
            else
                text = QStringLiteral("Press <b>Done</b> when the drawing is finished to "
                                      "optimise the geometry.");
            if (fresh && !xit->second.note.empty())
                text += QStringLiteral(" Last attempt: %1")
                            .arg(QString::fromStdString(xit->second.note).toHtmlEscaped());
            geoSummary->setText(text);
            return;
        }
        drawNote->setText(QStringLiteral("Optimised shape, projected onto its best-fit plane; "
                                         "bonds labelled with length. Atoms a0, a1...; bonds "
                                         "b0, b1..."));
        const osp::Molecule& shown = shown_xtb ? shown_xtb->molecule : m;
        const osp::GeometryResult g = shown_xtb ? shown_xtb->geometry : *shown_est;
        geoTable->setHorizontalHeaderLabels(
            {QStringLiteral("Measurement"),
             shown_xtb ? QStringLiteral("Calculated (xtb)") : QStringLiteral("Estimate"),
             QStringLiteral("Reference value"), QStringLiteral("Basis")});
        if (shown_xtb) canvas->set_molecule(shown_xtb->molecule);
        std::vector<QString> labels;
        for (const auto& b : g.bonds)
            labels.push_back(QString::number(b.length, 'f', 2) + QStringLiteral(" A"));
        canvas->set_optimized(g.layout2d, labels);
        if (shown_xtb) {
            QString conf;
            if (!xit->second.conformers.empty()) {
                const auto& c = xit->second.conformers[static_cast<std::size_t>(xit->second.chosen)];
                conf = QStringLiteral("Conformer %1 of %2 (%3 kJ/mol above the lowest, %4% "
                                      "at 298 K). %5<br>")
                           .arg(xit->second.chosen + 1)
                           .arg(xit->second.conformers.size())
                           .arg(c.relative_kj, 0, 'f', 1)
                           .arg(c.population * 100.0, 0, 'f', 1)
                           .arg(QString::fromStdString(xit->second.search_detail).toHtmlEscaped());
            }
            geoSummary->setText(
                conf + QStringLiteral("<b>Calculated:</b> %1. Hydrogens added (%2 atoms); "
                                      "reference values shown for comparison.")
                           .arg(QString::fromStdString(shown_xtb->detail).toHtmlEscaped())
                           .arg(shown_xtb->molecule.atoms.size()));
        } else {
            geoSummary->setText(
                QStringLiteral("<b>Estimate</b> (xtb not used: %1). %2 bonds, %3 angles - %4. "
                               "From reference data, heavy atoms only; not calculated.")
                    .arg(QString::fromStdString(xit->second.note).toHtmlEscaped())
                    .arg(g.bonds.size())
                    .arg(g.angles.size())
                    .arg(QString::fromStdString(g.detail)));
        }
        auto sym = [](osp::BondOrder o) {
            switch (o) {
                case osp::BondOrder::Double: return QStringLiteral("=");
                case osp::BondOrder::Triple: return QStringLiteral("#");
                case osp::BondOrder::Aromatic: return QStringLiteral(":");
                default: return QStringLiteral("-");
            }
        };
        auto element_of = [&](int idx) {
            for (const auto& a : shown.atoms)
                if (a.index == idx) return QString::fromStdString(a.element);
            return QStringLiteral("?");
        };
        int row = 0;
        geoTable->setRowCount(static_cast<int>(g.bonds.size() + g.angles.size()));
        for (std::size_t k = 0; k < g.bonds.size(); ++k) {
            const auto& b = g.bonds[k];
            geoTable->setItem(row, 0, new QTableWidgetItem(
                QStringLiteral("Bond b%1: %2(a%3) %4 %5(a%6)")
                    .arg(k).arg(element_of(b.begin)).arg(b.begin).arg(sym(b.order))
                    .arg(element_of(b.end)).arg(b.end)));
            geoTable->setItem(row, 1, new QTableWidgetItem(
                QString::number(b.length, 'f', 3) + QStringLiteral(" A")));
            geoTable->setItem(row, 2, new QTableWidgetItem(
                QString::number(b.ideal, 'f', 2) + QStringLiteral(" A")));
            geoTable->setItem(row, 3, new QTableWidgetItem(
                shown_xtb ? QStringLiteral("xtb calculated (reference: %1)")
                                .arg(QString::fromStdString(b.source))
                          : QStringLiteral("estimate (reference: %1)")
                                .arg(QString::fromStdString(b.source))));
            ++row;
        }
        for (const auto& a : g.angles) {
            QString hyb;
            for (const auto& ga : g.atoms)
                if (ga.index == a.centre) hyb = QString::fromStdString(ga.hybridization);
            geoTable->setItem(row, 0, new QTableWidgetItem(
                QStringLiteral("Angle a%1-a%2-a%3 (%4 at %5)")
                    .arg(a.a).arg(a.centre).arg(a.c).arg(element_of(a.centre)).arg(hyb)));
            geoTable->setItem(row, 1, new QTableWidgetItem(
                QString::number(a.degrees, 'f', 1) + QStringLiteral(" deg")));
            geoTable->setItem(row, 2, new QTableWidgetItem(
                QString::number(a.ideal, 'f', 1) + QStringLiteral(" deg")));
            geoTable->setItem(row, 3, new QTableWidgetItem(
                shown_xtb ? QStringLiteral("xtb calculated (reference: hybridisation)")
                          : QStringLiteral("estimate (reference: hybridisation)")));
            ++row;
        }
        for (const auto& note : g.notes) {
            geoTable->insertRow(row);
            geoTable->setItem(row, 0, new QTableWidgetItem(QStringLiteral("Note")));
            geoTable->setItem(row, 3, new QTableWidgetItem(QString::fromStdString(note)));
            ++row;
        }
        fit_columns(geoTable);
    };

    // want >= 0 selects that row after the rebuild (e.g. a just-added entry).
    std::function<void()> on_workbench_changed = [] {};
    auto wbRefresh = [&](int want = -1) {
        const int keep = want >= 0 ? want : entryList->currentRow();
        entryList->blockSignals(true);
        drawEntryBox->blockSignals(true);
        entryList->clear();
        drawEntryBox->clear();
        const int rxn_keep = rxnTargetBox->currentIndex();
        rxnTargetBox->blockSignals(true);
        rxnTargetBox->clear();
        for (const auto& e : wb.entries()) {
            const auto& m = e.molecule;
            const QString text =
                QStringLiteral("%1  -  %2").arg(QString::fromStdString(m.id),
                                                QString::fromStdString(m.name));
            auto* item = new QListWidgetItem(text);
            item->setToolTip(
                QStringLiteral("stereo %1, %2 atoms, %3 bonds")
                    .arg(qstr(osp::to_string(m.stereo)))
                    .arg(m.atoms.size())
                    .arg(m.bonds.size()));
            entryList->addItem(item);
            drawEntryBox->addItem(text);
            rxnTargetBox->addItem(text);
        }
        if (keep >= 0 && keep < entryList->count())
            entryList->setCurrentRow(keep);
        else if (entryList->count() > 0)
            entryList->setCurrentRow(std::min(std::max(keep, 0),
                                              entryList->count() - 1));
        drawEntryBox->setCurrentIndex(entryList->currentRow());
        rxnTargetBox->setCurrentIndex(rxn_keep >= 0 && rxn_keep < rxnTargetBox->count()
                                          ? rxn_keep
                                          : entryList->currentRow());
        rxnTargetBox->blockSignals(false);
        entryList->blockSignals(false);
        drawEntryBox->blockSignals(false);

        const int sel = entryList->currentRow();
        const bool has_sel =
            sel >= 0 && static_cast<std::size_t>(sel) < wb.entries().size();
        for (QPushButton* b : {dupBtn, removeBtn, updateBtn, renameBtn, reidBtn,
                               encodeBtn, rtBtn, addAtomBtn, mixBtn,
                               casAttachBtn, casClearBtn})
            b->setEnabled(has_sel);
        clearBtn->setEnabled(wb.size() > 0);
        if (has_sel) {
            const auto& e = wb.entries()[static_cast<std::size_t>(sel)];
            const auto& m = e.molecule;
            factId->setText(QString::fromStdString(m.id));
            factName->setText(QString::fromStdString(m.name));
            factStereo->setText(
                QStringLiteral("%1 (%2 stereocentre(s))")
                    .arg(qstr(osp::to_string(m.stereo)))
                    .arg(m.stereocentre_count()));
            factSize->setText(QStringLiteral("%1 atoms, %2 bonds")
                                  .arg(m.atoms.size())
                                  .arg(m.bonds.size()));
            factMixture->setText(
                !m.mixture_known
                    ? QStringLiteral("unknown")
                    : (m.is_mixture
                           ? QStringLiteral("yes, %1 fragments").arg(m.fragment_count)
                           : QStringLiteral("no (single component)")));
            factSource->setText(
                QStringLiteral("%1, %2")
                    .arg(QString::fromStdString(e.source),
                         e.format.has_value()
                             ? qstr(osp::to_string(*e.format))
                             : QStringLiteral("curated/manual")));
            factCodec->setText(m.codec_provenance.empty()
                                   ? QStringLiteral("(none)")
                                   : QString::fromStdString(m.codec_provenance));
            factCas->setText(QString::fromStdString(
                wb.cas_summary(static_cast<std::size_t>(sel))));
            canvas->set_molecule(m);
            apply_check(m);
            apply_geometry(m);
            update_index_ranges(m);
            casTargetLabel->setText(
                QStringLiteral("Selected molecule: <b>%1</b>")
                    .arg(selected_label().toHtmlEscaped()));
        } else {
            for (QLabel* l : {factId, factName, factStereo, factSize, factMixture,
                              factSource, factCodec, factCas})
                l->clear();
            factId->setText(QStringLiteral("(no molecule selected)"));
            canvas->set_molecule(osp::Molecule{});
            apply_check(osp::Molecule{});
            apply_geometry(osp::Molecule{});
            update_index_ranges(osp::Molecule{});
            for (QPushButton* b : {rmAtomBtn, addBondBtn, atomStereoBtn,
                                   rmBondBtn, bondStereoBtn})
                b->setEnabled(false);
            casTargetLabel->setText(QStringLiteral(
                "No molecule selected (choose one in the Molecules tab)"));
        }
        const auto issues = wb.validate();
        QString status =
            issues.empty()
                ? QStringLiteral("Validation: all %1 molecules OK").arg(wb.size())
                : QStringLiteral("Validation: %1 note(s) across %2 molecules")
                      .arg(issues.size())
                      .arg(wb.size());
        for (const auto& issue : issues)
            status += QStringLiteral("\n  %1: %2")
                          .arg(issue.molecule_id.c_str(), issue.message.c_str());
        wbStatus->setText(status);
        // Workbench ids are search targets too: keep the Routes tab in sync.
        if (refresh_search_targets()) refresh_search_results();
        on_workbench_changed();  // Calculations tab molecule list
    };

    QObject::connect(entryList, &QListWidget::currentRowChanged,
                     [&](int) { wbRefresh(); });
    QObject::connect(drawEntryBox, &QComboBox::currentIndexChanged,
                     [&](int i) {
                         if (i >= 0 && i != entryList->currentRow())
                             entryList->setCurrentRow(i);
                     });
    auto xtb_timer = new QTimer(&window);
    xtb_timer->setInterval(200);
    auto xtb_clock = std::make_shared<QElapsedTimer>();
    QObject::connect(xtb_timer, &QTimer::timeout, [&] {
        if (!xtb_future->valid()) return;
        if (xtb_future->wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            doneBtn->setText(QStringLiteral("Optimising... %1 s").arg(xtb_clock->elapsed() / 1000));
            return;
        }
        xtb_timer->stop();
        XtbEntry entry = xtb_future->get();
        doneBtn->setText(QStringLiteral("Done - optimise geometry"));
        doneBtn->setEnabled(true);
        const XtbJob job = *xtb_job;
        entry.signature = job.signature;
        const bool calculated = entry.result.ok;
        const QString detail = QString::fromStdString(
            calculated ? (entry.search_detail.empty() ? entry.result.detail : entry.search_detail)
                       : entry.note);
        xtb_results[job.id] = std::move(entry);
        wbRefresh();
        report(drawStatus, calculated
                               ? QStringLiteral("Geometry calculated with xtb: %1").arg(detail)
                               : QStringLiteral("Showing an estimate - xtb not used: %1").arg(detail));
    });
    // Optimise the finished drawing in the background: xtb (optionally a
    // conformer search); if xtb is missing or fails, the reference-data
    // estimate is shown instead, with the reason.
    auto start_job = [&](const osp::Molecule& mol, bool conformers) {
        *xtb_job = {mol.id, signature(mol)};
        osp::XtbRunnerOptions opts = gui_xtb;
        // Larger molecules need longer: 5 min plus 3 s per atom (incl. H).
        const auto check = osp::check_structure(mol);
        const long long atoms =
            static_cast<long long>(mol.atoms.size()) + check.implicit_hydrogens;
        opts.timeout_ms = std::min(osp::kMaxRunnerTimeoutMs, 300000LL + 3000LL * atoms);
        *xtb_future = std::async(std::launch::async, [mol, opts, conformers] {
            XtbEntry e;
            if (opts.xtb_path.empty()) {
                e.note = "xtb not found (set OSP_XTB, add xtb to PATH or use Locate xtb)";
            } else if (!conformers) {
                e.result = osp::optimize_with_xtb(mol, opts);
                if (!e.result.ok) e.note = e.result.detail;
            } else {
                osp::XtbConformerSearch s = osp::search_conformers_xtb(mol, opts);
                e.search_detail = s.detail;
                if (s.conformers.empty()) {
                    e.note = s.detail;
                } else {
                    e.result = s.conformers.front().result;
                    e.conformers = std::move(s.conformers);
                }
            }
            if (!e.result.ok) {
                e.estimate = true;
                e.est = osp::optimize_geometry(mol);
            }
            return e;
        });
        doneBtn->setEnabled(false);
        doneBtn->setText(QStringLiteral("Optimising..."));
        xtb_clock->start();
        xtb_timer->start();
        statusBar->showMessage(QStringLiteral("Optimising the geometry of %1...")
                                   .arg(QString::fromStdString(mol.id)));
        wbRefresh();
    };
    QObject::connect(doneBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) {
            report(drawStatus, QStringLiteral("Select or create a molecule first."));
            return;
        }
        if (xtb_future->valid()) {
            report(drawStatus, QStringLiteral("An optimisation is still running."));
            return;
        }
        const osp::Molecule mol = wb.entries()[static_cast<std::size_t>(sel)].molecule;
        if (mol.atoms.empty()) {
            report(drawStatus, QStringLiteral("Nothing to optimise yet - add atoms first."));
            return;
        }
        for (const auto& i : osp::check_structure(mol).issues)
            if (i.severity == osp::CheckSeverity::Error) {
                report(drawStatus, QStringLiteral("Fix the structure first: %1")
                                       .arg(QString::fromStdString(i.message)));
                return;
            }
        start_job(mol, confCheck->isChecked());
    });
    QObject::connect(locateXtbBtn, &QPushButton::clicked, [&] {
        const QString path = QFileDialog::getOpenFileName(
            &window, QStringLiteral("Locate the xtb executable"), QString(),
            QStringLiteral("xtb (xtb.exe xtb)"));
        if (path.isEmpty()) return;
        const auto found = osp::locate_xtb(path.toStdString());
        if (!found) {
            report(drawStatus, QStringLiteral("That file is not an xtb executable."));
            return;
        }
        gui_xtb.xtb_path = *found;
        settings.setValue(QStringLiteral("xtb/path"), path);
        update_xtb_button();
        report(drawStatus, QStringLiteral("xtb set to %1 - press Done to calculate.")
                               .arg(QString::fromStdString(*found)));
    });
    QObject::connect(confCheck, &QCheckBox::toggled, [&](bool on) {
        settings.setValue(QStringLiteral("xtb/conformers"), on);
    });
    QObject::connect(confBox, &QComboBox::currentIndexChanged, [&](int k) {
        const int sel = selected_index();
        if (sel < 0 || k < 0) return;
        const auto it = xtb_results.find(wb.entries()[static_cast<std::size_t>(sel)].molecule.id);
        if (it == xtb_results.end() || k >= static_cast<int>(it->second.conformers.size())) return;
        it->second.chosen = k;
        it->second.result = it->second.conformers[static_cast<std::size_t>(k)].result;
        wbRefresh();
    });
    QObject::connect(xtbCopyBtn, &QPushButton::clicked, [&] {
        if (!shown_xtb) return;
        QGuiApplication::clipboard()->setText(QString::fromStdString(shown_xtb->xyz));
        report(drawStatus, QStringLiteral("Copied the xtb XYZ (%1 atoms) to the clipboard.")
                               .arg(shown_xtb->molecule.atoms.size()));
    });
    QObject::connect(loadExBtn, &QPushButton::clicked, [&] {
        const QString key = exampleBox->currentData().toString();
        QString fmt = QStringLiteral("MOL");
        if (key == QStringLiteral("mol-ethanol")) {
            structEdit->setPlainText(QString::fromStdString(osp::fixture_mol_ethanol()));
        } else if (key == QStringLiteral("mol-chiral-specified")) {
            structEdit->setPlainText(
                QString::fromStdString(osp::fixture_mol_chiral_specified()));
        } else if (key == QStringLiteral("mol-chiral-unspecified")) {
            structEdit->setPlainText(
                QString::fromStdString(osp::fixture_mol_chiral_unspecified()));
        } else if (key == QStringLiteral("mol-mixture")) {
            structEdit->setPlainText(QString::fromStdString(osp::fixture_mol_mixture()));
        } else if (key == QStringLiteral("sdf-two")) {
            structEdit->setPlainText(
                QString::fromStdString(osp::fixture_sdf_two_records()));
            fmt = QStringLiteral("SDF");
        } else {
            structEdit->setPlainText(key);
            fmt = QStringLiteral("SMILES");
        }
        formatBox->setCurrentText(fmt);
        report(editStatus, QStringLiteral("Example loaded (%1). Click \"Add as "
                                          "new molecule\" to keep it.")
                               .arg(fmt));
    });
    auto structure_text = [&]() -> std::optional<std::string> {
        const std::string text = structEdit->toPlainText().toStdString();
        if (text.find_first_not_of(" \t\r\n") == std::string::npos)
            return std::nullopt;
        return text;
    };
    QObject::connect(addBtn, &QPushButton::clicked, [&] {
        const auto text = structure_text();
        if (!text) {
            report(editStatus, QStringLiteral("Nothing to add: the structure box is empty."));
            return;
        }
        const osp::DecodeStatus st = wb.add_from_structure(
            *text, gui_format(formatBox->currentText()), "gui:manual-entry");
        if (st == osp::DecodeStatus::Ok) {
            structEdit->clear();
            wbRefresh(static_cast<int>(wb.size()) - 1);
            report(editStatus, QStringLiteral("Added %1.").arg(selected_label()));
        } else {
            report(editStatus, QStringLiteral("Could not add: %1")
                                   .arg(qstr(osp::to_string(st))));
        }
    });
    QObject::connect(updateBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        const auto text = structure_text();
        if (!text) {
            report(editStatus, QStringLiteral("Nothing to apply: the structure box is empty."));
            return;
        }
        const osp::DecodeStatus st = wb.update_from_structure(
            static_cast<std::size_t>(sel), *text,
            gui_format(formatBox->currentText()), "gui:manual-edit");
        wbRefresh();
        report(editStatus, st == osp::DecodeStatus::Ok
                               ? QStringLiteral("Replaced structure of %1.")
                                     .arg(selected_label())
                               : QStringLiteral("Could not replace: %1")
                                     .arg(qstr(osp::to_string(st))));
    });
    QObject::connect(removeBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        const QString label = selected_label();
        if (sel < 0 || !wb.remove_entry(static_cast<std::size_t>(sel))) return;
        wbRefresh();
        report(editStatus, QStringLiteral("Removed %1.").arg(label));
    });
    QObject::connect(clearBtn, &QPushButton::clicked, [&] {
        wb.clear();
        wbRefresh();
        report(editStatus, QStringLiteral("Removed all molecules."));
    });
    QObject::connect(dupBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        const std::string base =
            wb.entries()[static_cast<std::size_t>(sel)].molecule.id;
        std::string cand = base + "-copy";
        int n = 2;
        while (wb.find_by_id(cand).has_value())
            cand = base + "-copy" + std::to_string(n++);
        if (wb.duplicate_entry(static_cast<std::size_t>(sel), cand)) {
            wbRefresh(static_cast<int>(wb.size()) - 1);
            report(editStatus, QStringLiteral("Duplicated as %1.").arg(cand.c_str()));
        } else {
            report(editStatus, QStringLiteral("Could not duplicate."));
        }
    });
    QObject::connect(newBtn, &QPushButton::clicked, [&] {
        std::string id = newIdEdit->text().trimmed().toStdString();
        if (id.empty()) {
            int n = 1;
            while (wb.find_by_id("drawing-" + std::to_string(n)).has_value())
                ++n;
            id = "drawing-" + std::to_string(n);
        }
        if (wb.find_by_id(id).has_value()) {
            report(editStatus, QStringLiteral("ID %1 is already in use.").arg(id.c_str()));
            return;
        }
        wb.add_empty(id, "Drawing " + id, "gui:manual-drawing");
        newIdEdit->clear();
        wbRefresh(static_cast<int>(wb.size()) - 1);
        report(editStatus, QStringLiteral("Created empty molecule %1 - draw it in "
                                          "the Drawing tab.")
                               .arg(id.c_str()));
    });
    QObject::connect(renameBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        const std::string name = renameEdit->text().trimmed().toStdString();
        if (sel < 0 || !wb.rename_entry(static_cast<std::size_t>(sel), name)) {
            report(editStatus, QStringLiteral("Enter a non-empty name to rename."));
            return;
        }
        renameEdit->clear();
        wbRefresh();
        report(editStatus, QStringLiteral("Renamed to %1.").arg(name.c_str()));
    });
    QObject::connect(reidBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        const std::string nid = reidEdit->text().trimmed().toStdString();
        if (sel < 0 || !wb.reidentify_entry(static_cast<std::size_t>(sel), nid)) {
            report(editStatus, QStringLiteral(
                                   "Enter a non-empty ID that is not already in use."));
            return;
        }
        reidEdit->clear();
        wbRefresh();
        report(editStatus, QStringLiteral("ID changed to %1.").arg(nid.c_str()));
    });
    QObject::connect(encodeBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        std::string detail;
        const auto text = wb.encode_entry(static_cast<std::size_t>(sel),
                                          gui_format(rtFormatBox->currentText()),
                                          detail);
        if (text) {
            previewEdit->setPlainText(QString::fromStdString(*text));
            report(rtStatus, QStringLiteral("Exported as %1 (%2).")
                                 .arg(rtFormatBox->currentText(), detail.c_str()));
        } else {
            previewEdit->clear();
            report(rtStatus, QStringLiteral("Could not export: %1").arg(detail.c_str()));
        }
    });
    QObject::connect(rtBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        const osp::RoundTripReport rep = wb.round_trip_entry(
            static_cast<std::size_t>(sel),
            gui_format(rtFormatBox->currentText()));
        previewEdit->setPlainText(QString::fromStdString(rep.encoded_text));
        QString detail = QString::fromStdString(rep.detail);
        if (!detail.isEmpty()) detail[0] = detail[0].toUpper();
        report(rtStatus, rep.stable() ? detail
                                      : QStringLiteral("Warning - the molecule "
                                                       "changed: %1").arg(detail));
    });

    // ---- drawing ----
    // Drawing feedback: the first structure error (if any) comes first so a
    // bad edit is named immediately, with its location.
    auto draw_report = [&](const QString& msg) { report(drawStatus, structure_note() + msg); };
    QObject::connect(addAtomBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        const bool ok = wb.add_atom_to_entry(
            static_cast<std::size_t>(sel),
            elemBox->currentText().toStdString(), chargeSpin->value(), false);
        wbRefresh();
        draw_report(ok ? QStringLiteral("Atom added.")
                              : QStringLiteral("Could not add the atom."));
    });
    QObject::connect(rmAtomBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        const bool ok = wb.remove_atom_from_entry(
            static_cast<std::size_t>(sel), rmAtomSpin->value());
        wbRefresh();
        draw_report(ok ? QStringLiteral("Atom a%1 removed.").arg(rmAtomSpin->value())
                              : QStringLiteral("No atom a%1.").arg(rmAtomSpin->value()));
    });
    QObject::connect(addBondBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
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
        wbRefresh();
        draw_report(
               ok ? QStringLiteral("Bond added.")
                  : QStringLiteral("Could not add the bond (same atom, missing "
                                   "atom or bond already exists)."));
    });
    QObject::connect(rmBondBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        const int b = rmBondSpin->value();
        const bool ok = wb.remove_bond_from_entry(static_cast<std::size_t>(sel),
                                                  static_cast<std::size_t>(b));
        wbRefresh();
        draw_report(ok ? QStringLiteral("Bond b%1 removed.").arg(b)
                              : QStringLiteral("No bond b%1.").arg(b));
    });
    QObject::connect(atomStereoBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        std::string cfg;
        if (configBox->currentText() != QStringLiteral("(none)"))
            cfg = configBox->currentText().toStdString();
        const bool ok = wb.set_atom_stereo(
            static_cast<std::size_t>(sel), scAtomSpin->value(),
            centreCheck->isChecked(), cfg);
        wbRefresh();
        draw_report(ok ? QStringLiteral("Atom stereo updated.")
                              : QStringLiteral("Could not update atom a%1.")
                                    .arg(scAtomSpin->value()));
    });
    QObject::connect(bondStereoBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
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
        wbRefresh();
        draw_report(ok ? QStringLiteral("Bond stereo updated.")
                              : QStringLiteral("Could not update bond b%1.")
                                    .arg(sbBondSpin->value()));
    });
    QObject::connect(mixBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        const bool ok = wb.set_entry_mixture(
            static_cast<std::size_t>(sel),
            static_cast<std::size_t>(fragSpin->value()));
        wbRefresh();
        draw_report(ok ? QStringLiteral("Mixture updated.")
                              : QStringLiteral("Could not mark as mixture."));
    });

    // ---- CAS lookup ----
    // Last resolution kept for explicit attach (never auto-picked).
    auto cas_last = std::make_shared<osp::CasResolution>();
    auto run_cas_lookup = [&] {
        const std::string q = casQueryEdit->text().trimmed().toStdString();
        if (q.empty()) {
            report(casStatus, QStringLiteral("Enter a CAS number or name first."));
            return;
        }
        *cas_last = cas_resolver.resolve(q);
        casResultList->clear();
        for (const auto& hit : cas_last->merged.candidates) {
            const auto& rec = hit.record;
            auto* item = new QListWidgetItem(
                QStringLiteral("%1   CAS %2   (%3, %4)")
                    .arg(QString::fromStdString(rec.preferred_name),
                         QString::fromStdString(rec.cas.dotted()),
                         qstr(osp::to_string(rec.confidence)),
                         qstr(osp::to_string(hit.kind))));
            item->setToolTip(QString::fromStdString(osp::substance_summary(rec)));
            casResultList->addItem(item);
        }
        const std::size_t n = cas_last->merged.candidates.size();
        QString note;
        if (n == 0) {
            note = QStringLiteral("No match for \"%1\" in the fixtures or the "
                                  "local cache.")
                       .arg(QString::fromStdString(q));
        } else if (cas_last->merged.ambiguous) {
            // Ambiguous: never preselect - the user must choose explicitly.
            casResultList->setCurrentRow(-1);
            casResultList->clearSelection();
            note = QStringLiteral("%1 candidates match - select the right one, "
                                  "then attach it.")
                       .arg(n);
        } else {
            casResultList->setCurrentRow(0);
            note = QStringLiteral("1 match from %1%2.")
                       .arg(qstr(osp::to_string(cas_last->chosen_source)),
                            cas_last->from_cache ? QStringLiteral(" (cached)")
                                                 : QString());
        }
        report(casStatus, note);
        casDetail->setText(QString::fromStdString(cas_last->provenance));
    };
    QObject::connect(casLookupBtn, &QPushButton::clicked, run_cas_lookup);
    QObject::connect(casQueryEdit, &QLineEdit::returnPressed, run_cas_lookup);
    QObject::connect(casAttachBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0) return;
        if (cas_last->merged.candidates.empty()) {
            report(casStatus, QStringLiteral("Look up a query first."));
            return;
        }
        const int row = casResultList->currentRow();
        if (row < 0 || !casResultList->item(row)->isSelected() ||
            static_cast<std::size_t>(row) >= cas_last->merged.candidates.size()) {
            report(casStatus, QStringLiteral("Select a candidate first."));
            return;
        }
        std::string prov;
        const std::optional<osp::LookupRecord> rec =
            cas_resolver.select(*cas_last, static_cast<std::size_t>(row), prov);
        if (!rec) {
            report(casStatus, QString::fromStdString(prov));
            return;
        }
        const bool ok = wb.attach_cas_record(
            static_cast<std::size_t>(sel), *rec, cas_last->chosen_source,
            cas_last->from_cache, cas_last->merged.ambiguous,
            cas_last->merged.candidates.size(), prov, cas_last->query);
        wbRefresh();
        report(casStatus, ok ? QStringLiteral("Attached CAS %1 to %2.")
                                   .arg(QString::fromStdString(rec->cas.dotted()),
                                        selected_label())
                             : QStringLiteral("Could not attach."));
    });
    QObject::connect(casClearBtn, &QPushButton::clicked, [&] {
        const int sel = selected_index();
        if (sel < 0 || !wb.clear_cas_annotation(static_cast<std::size_t>(sel))) {
            report(casStatus, QStringLiteral("The selected molecule has no CAS "
                                             "annotation."));
            return;
        }
        wbRefresh();
        report(casStatus, QStringLiteral("CAS annotation removed from %1.")
                              .arg(selected_label()));
    });

    // ---- servers ----
    // OSP-AI-01: provider selection.
    auto ai_preset = [&]() {
        return osp::ai_provider_preset(aiProvider->currentData().toString().toStdString())
            .value_or(osp::ai_provider_presets().front());
    };
    auto ai_env_key = [](const std::string& var) -> QString {
        return var.empty() ? QString() : qEnvironmentVariable(var.c_str());
    };
    auto ai_effective_key = [&]() -> std::string {
        const QString typed = aiKey->text().trimmed();
        if (!typed.isEmpty()) return typed.toStdString();
        return ai_env_key(ai_preset().key_env).toStdString();
    };
    auto ai_config = [&]() {
        osp::AiServerConfig c;
        c.preset = ai_preset();
        c.base_url = c.preset.kind == osp::AiProviderKind::LocalLlamaCpp
                         ? QStringLiteral("http://%1:%2/v1")
                               .arg(aiHost->text().trimmed())
                               .arg(aiPort->value())
                               .toStdString()
                         : aiBaseUrl->text().trimmed().toStdString();
        c.model = aiModelBox->currentText().trimmed().toStdString();
        c.api_key = ai_effective_key();
        return c;
    };
    auto ai_save = [&](const QString& id) {
        const QString pre = QStringLiteral("ai/") + id + QStringLiteral("/");
        settings.setValue(QStringLiteral("ai/host"), aiHost->text().trimmed());
        settings.setValue(QStringLiteral("ai/port"), aiPort->value());
        settings.setValue(pre + QStringLiteral("base_url"), aiBaseUrl->text().trimmed());
        settings.setValue(pre + QStringLiteral("model"), aiModelBox->currentText().trimmed());
        if (aiRememberKey->isChecked() && !aiKey->text().trimmed().isEmpty())
            settings.setValue(pre + QStringLiteral("key_dpapi"), protect_key(aiKey->text().trimmed()));
        else if (!aiRememberKey->isChecked())
            settings.remove(pre + QStringLiteral("key_dpapi"));
    };
    auto current_ai_id = std::make_shared<QString>();
    auto ai_load = [&] {
        const osp::AiProviderPreset pr = ai_preset();
        const QString id = QString::fromStdString(pr.id);
        const QString pre = QStringLiteral("ai/") + id + QStringLiteral("/");
        const bool local = pr.kind == osp::AiProviderKind::LocalLlamaCpp;
        aiLocalRow->setVisible(local);
        aiForm->labelForField(aiLocalRow)->setVisible(local);
        for (QWidget* w : std::initializer_list<QWidget*>{aiBaseUrl, aiKeyRow}) {
            w->setVisible(!local);
            aiForm->labelForField(w)->setVisible(!local);
        }
        aiPromptBtn->setVisible(true);
        aiBaseUrl->setText(settings.value(pre + QStringLiteral("base_url"),
                                          QString::fromStdString(pr.base_url)).toString());
        aiModelBox->clear();
        const QString model = settings.value(pre + QStringLiteral("model"),
                                             QString::fromStdString(local ? ai_cfg.model
                                                                          : pr.default_model))
                                  .toString();
        for (const auto& m : pr.models) aiModelBox->addItem(QString::fromStdString(m));
        if (!model.isEmpty() && aiModelBox->findText(model) < 0) aiModelBox->addItem(model);
        aiModelBox->setCurrentText(model);
        const QString stored = unprotect_key(settings.value(pre + QStringLiteral("key_dpapi")).toString());
        aiKey->setText(stored);
        aiRememberKey->setChecked(!stored.isEmpty());
        const QString env = ai_env_key(pr.key_env);
        aiKey->setPlaceholderText(
            !env.isEmpty() ? QStringLiteral("using %1 from the environment (%2)")
                                 .arg(QString::fromStdString(pr.key_env),
                                      QString::fromStdString(osp::redact_secret(env.toStdString())))
            : pr.key_env.empty() ? QStringLiteral("API key")
                                 : QStringLiteral("API key (or set %1)")
                                       .arg(QString::fromStdString(pr.key_env)));
        aiHint->setText(
            local ? QStringLiteral("Private: prompts stay on your own workstation. Expected "
                                   "profile: %1")
                        .arg(QString::fromStdString(osp::redacted_endpoint_label(ai_cfg)))
                  : QStringLiteral("Prompts and data you send are processed by %1 under your "
                                   "account. Key: %2.")
                        .arg(QString::fromStdString(pr.name), QString::fromStdString(pr.key_hint)));
        aiState->setText(QStringLiteral("Not tested."));
        aiModel->clear();
        *current_ai_id = id;
    };
    {
        const int idx = aiProvider->findData(settings.value(QStringLiteral("ai/provider"),
                                                            QStringLiteral("local")));
        aiProvider->setCurrentIndex(idx >= 0 ? idx : 0);
        ai_load();
    }
    QObject::connect(aiProvider, &QComboBox::currentIndexChanged, [&](int) {
        if (!current_ai_id->isEmpty()) ai_save(*current_ai_id);
        settings.setValue(QStringLiteral("ai/provider"), aiProvider->currentData().toString());
        ai_load();
    });
    QObject::connect(aiShowKey, &QCheckBox::toggled, [&](bool on) {
        aiKey->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
    });
    QObject::connect(aiRememberKey, &QCheckBox::toggled, [&](bool) { ai_save(*current_ai_id); });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, [&] { ai_save(*current_ai_id); });

    QObject::connect(aiTestBtn, &QPushButton::clicked, [&] {
        ai_save(*current_ai_id);
        const osp::AiServerConfig cfg = ai_config();
#ifdef OSP_GUI_HAS_QTNETWORK
        if (cfg.preset.kind == osp::AiProviderKind::LocalLlamaCpp) {
            const QString host = aiHost->text().trimmed();
            const int port = aiPort->value();
            if (host.isEmpty()) {
                report(aiState, QStringLiteral("Enter the AI server host first."));
                return;
            }
            QApplication::setOverrideCursor(Qt::WaitCursor);
            QElapsedTimer t;
            t.start();
            QByteArray body;
            QString err;
            const int code = http_get(host, port, QStringLiteral("/health"), body, err);
            const qint64 ms = t.elapsed();
            aiModel->clear();
            if (code == 0) {
                report(aiState, QStringLiteral("Unreachable: %1").arg(err));
            } else if (code == 200) {
                report(aiState, QStringLiteral("Connected - server healthy (%1 ms).").arg(ms));
                QByteArray models;
                QString err2;
                if (http_get(host, port, QStringLiteral("/v1/models"), models, err2) == 200) {
                    const auto parsed = osp::parse_models_response(
                        osp::AiApiStyle::OpenAICompatible, 200, models.toStdString(), "");
                    QStringList ids;
                    for (const auto& m : parsed.models) ids << QString::fromStdString(m);
                    aiModel->setText(ids.isEmpty() ? QStringLiteral("(not reported)")
                                                   : ids.join(QStringLiteral(", ")));
                    if (!ids.isEmpty() && aiModelBox->currentText().isEmpty())
                        aiModelBox->setCurrentText(ids.front());
                } else {
                    aiModel->setText(QStringLiteral("(not reported)"));
                }
            } else if (code == 503) {
                report(aiState, QStringLiteral("Reachable, but the model is still loading "
                                               "(HTTP 503)."));
            } else {
                report(aiState, QStringLiteral("Reachable, but /health answered HTTP %1 - is "
                                               "this a llama.cpp server?")
                                    .arg(code));
            }
            QApplication::restoreOverrideCursor();
            return;
        }
        if (const auto issues = osp::validate_ai_config(cfg, false); !issues.empty()) {
            report(aiState, QStringLiteral("Cannot test yet: %1")
                                .arg(QString::fromStdString(issues.front())));
            return;
        }
        QApplication::setOverrideCursor(Qt::WaitCursor);
        QElapsedTimer t;
        t.start();
        int status = 0;
        QByteArray body;
        QString err;
        const bool sent = ai_http(osp::build_models_request(cfg), status, body, err);
        QApplication::restoreOverrideCursor();
        if (!sent) {
            report(aiState, QStringLiteral("Could not reach %1: %2")
                                .arg(QString::fromStdString(cfg.base_url), err));
            return;
        }
        const auto res = osp::parse_models_response(cfg.preset.style, status, body.toStdString(),
                                                    cfg.api_key);
        if (!res.ok) {
            report(aiState, QString::fromStdString(res.error));
            return;
        }
        const QString keep = aiModelBox->currentText().trimmed();
        aiModelBox->clear();
        for (const auto& m : res.models) aiModelBox->addItem(QString::fromStdString(m));
        if (!keep.isEmpty()) aiModelBox->setCurrentText(keep);
        const bool listed = keep.isEmpty() || aiModelBox->findText(keep) >= 0;
        aiModel->setText(QStringLiteral("%1 model(s) available").arg(res.models.size()));
        report(aiState,
               QStringLiteral("Connected to %1 - key accepted, %2 model(s) available (%3 ms).%4")
                   .arg(QString::fromStdString(cfg.preset.name))
                   .arg(res.models.size())
                   .arg(t.elapsed())
                   .arg(keep.isEmpty() ? QStringLiteral(" Choose a model, then send a test prompt.")
                        : listed       ? QString()
                                       : QStringLiteral(" Note: model %1 is not in the list.")
                                             .arg(keep)));
        ai_save(*current_ai_id);
#else
        (void)cfg;
        report(aiState, QStringLiteral("This build has no Qt Network module, so the connection "
                                       "test is unavailable."));
#endif
    });
    QObject::connect(aiPromptBtn, &QPushButton::clicked, [&] {
        ai_save(*current_ai_id);
        const osp::AiServerConfig cfg = ai_config();
#ifdef OSP_GUI_HAS_QTNETWORK
        if (const auto issues = osp::validate_ai_config(cfg, true); !issues.empty()) {
            report(aiState, QStringLiteral("Cannot send yet: %1")
                                .arg(QString::fromStdString(issues.front())));
            return;
        }
        QApplication::setOverrideCursor(Qt::WaitCursor);
        QElapsedTimer t;
        t.start();
        int status = 0;
        QByteArray body;
        QString err;
        const bool sent = ai_http(
            osp::build_chat_request(cfg, "Reply with the single word: ready"), status, body, err);
        QApplication::restoreOverrideCursor();
        if (!sent) {
            report(aiState, QStringLiteral("Could not reach %1: %2")
                                .arg(QString::fromStdString(cfg.base_url), err));
            return;
        }
        const auto res = osp::parse_chat_response(cfg.preset.style, status, body.toStdString(),
                                                  cfg.api_key);
        if (!res.ok) {
            report(aiState, QStringLiteral("Test prompt failed: %1")
                                .arg(QString::fromStdString(res.error)));
            return;
        }
        QString reply = QString::fromStdString(res.text).trimmed();
        if (reply.size() > 120) reply = reply.left(120) + QStringLiteral("...");
        aiModel->setText(QString::fromStdString(res.model.empty() ? cfg.model : res.model));
        report(aiState, QStringLiteral("%1 replied \"%2\" (%3 ms).")
                            .arg(QString::fromStdString(res.model.empty() ? cfg.model : res.model),
                                 reply)
                            .arg(t.elapsed()));
#else
        (void)cfg;
        report(aiState, QStringLiteral("This build has no Qt Network module."));
#endif
    });

    auto compTimer = new QTimer(&window);
    compTimer->setInterval(5000);
    auto comp_connected = std::make_shared<bool>(false);
    auto set_comp_connected = [&](bool on) {
        *comp_connected = on;
        compConnectBtn->setText(on ? QStringLiteral("Refresh") : QStringLiteral("Connect"));
        compDisconnectBtn->setEnabled(on);
        jobSubmitBtn->setEnabled(on);
        for (QWidget* w : std::initializer_list<QWidget*>{compHost, compPort, compToken, compId})
            w->setEnabled(!on);
        if (on && compAuto->isChecked())
            compTimer->start();
        else
            compTimer->stop();
    };
    auto fill_disc = [&](const std::vector<osp::DiscoveredRunner>& found, bool from_coordinator) {
        discTable->setRowCount(static_cast<int>(found.size()));
        int dr = 0;
        for (const auto& d : found) {
            const auto caps = osp::parse_capabilities(d.capabilities);
            auto cap = [&](const char* k) {
                const auto it = caps.find(k);
                return it == caps.end() ? QString() : QString::fromStdString(it->second);
            };
            const bool has_cuda = cap("cuda") == QStringLiteral("1");
            auto* cuda = new QTableWidgetItem(QString::fromStdString(osp::describe_cuda(caps)));
            if (has_cuda) cuda->setBackground(QColor(0xd8, 0xf5, 0xd0));
            const QString system = cap("os") + (cap("container") == QStringLiteral("1")
                                                    ? QStringLiteral(" (container)")
                                                    : QString());
            discTable->setItem(dr, 0, new QTableWidgetItem(QString::fromStdString(d.runner_id)));
            discTable->setItem(dr, 1, new QTableWidgetItem(QString::fromStdString(d.address)));
            discTable->setItem(dr, 2, cuda);
            discTable->setItem(dr, 3, new QTableWidgetItem(cap("cpus")));
            discTable->setItem(dr, 4, new QTableWidgetItem(cap("engines")));
            discTable->setItem(dr, 5, new QTableWidgetItem(system));
            discTable->setItem(dr, 6, new QTableWidgetItem(
                d.joined.empty() ? QStringLiteral("not joined")
                                 : QStringLiteral("working for %1").arg(QString::fromStdString(d.joined))));
            discTable->setItem(dr, 7, new QTableWidgetItem(
                d.seconds_since_seen <= 1 ? QStringLiteral("just now")
                                          : QStringLiteral("%1 s ago").arg(d.seconds_since_seen)));
            ++dr;
        }
        fit_columns(discTable);
        const auto with_cuda = std::count_if(found.begin(), found.end(), [](const auto& d) {
            const auto c = osp::parse_capabilities(d.capabilities);
            return c.count("cuda") && c.at("cuda") == "1";
        });
        discBox->setTitle(QStringLiteral("Discovered on this network - %1 runner(s), %2 with CUDA%3")
                              .arg(found.size())
                              .arg(with_cuda)
                              .arg(from_coordinator ? QString()
                                                    : QStringLiteral(" (heard by this app; connect for the "
                                                                     "coordinator's full list)")));
    };
    auto refresh_compute = [&] {
        osp::WorkerTcpTransport::Config tc;
        tc.host = compHost->text().trimmed().toStdString();
        tc.port = compPort->value();
        tc.allow_remote = true;
        tc.io_timeout = std::chrono::seconds(2);
        osp::WorkerTcpTransport transport(tc);
        osp::WorkerMessage q;
        q.type = osp::MessageType::Clients;
        q.token = compToken->text().toStdString();
        q.client_id = compId->text().trimmed().toStdString();
        const osp::WorkerMessage reply = transport.send(q);
        const auto roster = osp::decode_clients_reply(reply);
        const QString where = QStringLiteral("%1:%2").arg(compHost->text().trimmed())
                                  .arg(compPort->value());
        if (!roster) {
            auto it = reply.fields.find("Detail");
            if (it == reply.fields.end()) it = reply.fields.find("detail");
            const QString why = it != reply.fields.end()
                                    ? QString::fromStdString(it->second)
                                    : QStringLiteral("unexpected reply");
            report(compState, (*comp_connected ? QStringLiteral("Lost connection to %1: %2")
                                               : QStringLiteral("Could not connect to %1: %2"))
                                  .arg(where, why));
            set_comp_connected(false);
            return;
        }
        // Count other participants; this app is listed but never counted,
        // whatever role its own messages give it.
        std::size_t remote = 0, monitors = 0;
        for (const auto& c : *roster) {
            if (c.client_id == q.client_id) continue;
            if (c.role == "monitor")
                ++monitors;
            else
                ++remote;
        }
        clientsTable->clearContents();
        clientsTable->setRowCount(static_cast<int>(roster->size()));
        int row = 0;
        for (const auto& c : *roster) {
            QString id = QString::fromStdString(c.client_id);
            if (c.client_id == q.client_id) id += QStringLiteral(" (this app)");
            clientsTable->setItem(row, 0, new QTableWidgetItem(id));
            clientsTable->setItem(row, 1, new QTableWidgetItem(QString::fromStdString(c.peer)));
            clientsTable->setItem(row, 2, new QTableWidgetItem(QString::fromStdString(c.role)));
            clientsTable->setItem(row, 3, new QTableWidgetItem(
                c.seconds_since_seen <= 1 ? QStringLiteral("just now")
                                          : QStringLiteral("%1 s ago").arg(c.seconds_since_seen)));
            clientsTable->setItem(row, 4, new QTableWidgetItem(QString::number(c.active_leases)));
            clientsTable->setItem(row, 5, new QTableWidgetItem(QString::number(c.results_submitted)));
            clientsTable->setItem(row, 6, new QTableWidgetItem(QString::number(c.messages)));
            {
                const auto caps = osp::parse_capabilities(c.capabilities);
                auto* cuda = new QTableWidgetItem(
                    c.capabilities.empty() ? QString() : QString::fromStdString(osp::describe_cuda(caps)));
                if (caps.count("cuda") && caps.at("cuda") == "1")
                    cuda->setBackground(QColor(0xd8, 0xf5, 0xd0));
                clientsTable->setItem(row, 7, cuda);
                clientsTable->setItem(row, 8, new QTableWidgetItem(
                    caps.count("engines") ? QString::fromStdString(caps.at("engines")) : QString()));
            }
            ++row;
        }
        fit_columns(clientsTable);
        fill_disc(osp::decode_discovered_reply(reply), true);
        {
            const auto pool = osp::decode_pool_reply(reply);
            poolTable->setRowCount(static_cast<int>(pool.size()));
            int pr = 0;
            double total_ipm = 0.0;
            bool measured_units = false;
            for (const auto& m : pool) {
                if (m.weight_source == "measured") measured_units = true;
                total_ipm += m.weight;
            }
            for (const auto& m : pool) {
                auto* share = new QTableWidgetItem(QStringLiteral("%1 %").arg(m.share_pct, 0, 'f', 1));
                share->setBackground(QColor(0xd8, 0xe8, 0xf8));
                poolTable->setItem(pr, 0, new QTableWidgetItem(QString::fromStdString(m.runner_id)));
                poolTable->setItem(pr, 1, share);
                poolTable->setItem(pr, 2, new QTableWidgetItem(
                    m.weight_source == "measured" || measured_units
                        ? QStringLiteral("%1 items/min").arg(m.weight, 0, 'f', 1)
                        : QStringLiteral("%1 (benchmark)").arg(m.weight, 0, 'f', 0)));
                poolTable->setItem(pr, 3, new QTableWidgetItem(
                    m.weight_source == "measured" ? QStringLiteral("measured jobs") : QStringLiteral("benchmark")));
                poolTable->setItem(pr, 4, new QTableWidgetItem(QString::number(m.slots)));
                poolTable->setItem(pr, 5, new QTableWidgetItem(
                    m.seconds_per_item > 0 ? QStringLiteral("%1 s").arg(m.seconds_per_item, 0, 'f', 2) : QString()));
                poolTable->setItem(pr, 6, new QTableWidgetItem(QString::number(m.items_done)));
                poolTable->setItem(pr, 7, new QTableWidgetItem(QString::number(m.queued)));
                poolTable->setItem(pr, 8, new QTableWidgetItem(QString::number(m.running)));
                ++pr;
            }
            fit_columns(poolTable);
            const auto batches = osp::decode_batches_reply(reply);
            QString btext;
            if (!batches.empty()) {
                const auto& b = batches.back();
                btext = QStringLiteral(" - last divided job %1: %2/%3 parts done (%4)")
                            .arg(QString::fromStdString(b.batch_id))
                            .arg(b.done)
                            .arg(b.parts)
                            .arg(QString::fromStdString(b.plan));
            }
            poolBox->setTitle(QStringLiteral("Runner pool - %1 runner(s)%2").arg(pool.size()).arg(btext));
            (void)total_ipm;
        }
        {
            const auto pending = osp::decode_pending_reply(reply);
            const QString keep_code = pendingTable->currentRow() >= 0 && pendingTable->item(pendingTable->currentRow(), 0)
                                          ? pendingTable->item(pendingTable->currentRow(), 0)->text()
                                          : QString();
            pendingTable->setRowCount(static_cast<int>(pending.size()));
            int pr = 0;
            for (const auto& p : pending) {
                auto* code = new QTableWidgetItem(QString::fromStdString(p.code));
                QFont f = code->font();
                f.setBold(true);
                code->setFont(f);
                pendingTable->setItem(pr, 0, code);
                pendingTable->setItem(pr, 1, new QTableWidgetItem(QString::fromStdString(p.runner_id)));
                pendingTable->setItem(pr, 2, new QTableWidgetItem(QString::fromStdString(p.address)));
                pendingTable->setItem(pr, 3, new QTableWidgetItem(QString::fromStdString(
                                                 osp::describe_cuda(osp::parse_capabilities(p.capabilities)))));
                pendingTable->setItem(pr, 4, new QTableWidgetItem(QStringLiteral("%1 s").arg(p.seconds_waiting)));
                if (QString::fromStdString(p.code) == keep_code) pendingTable->selectRow(pr);
                ++pr;
            }
            fit_columns(pendingTable);
            const auto paired = osp::decode_paired_reply(reply);
            pairedTable->setRowCount(static_cast<int>(paired.size()));
            int qr = 0;
            for (const auto& p : paired) {
                pairedTable->setItem(qr, 0, new QTableWidgetItem(QString::fromStdString(p.runner_id)));
                pairedTable->setItem(qr, 1, new QTableWidgetItem(
                                                QDateTime::fromSecsSinceEpoch(p.created_epoch).toString(
                                                    QStringLiteral("yyyy-MM-dd HH:mm"))));
                ++qr;
            }
            fit_columns(pairedTable);
            pairBox->setTitle(QStringLiteral("Join requests (%1) and paired runners (%2)")
                                  .arg(pending.size())
                                  .arg(paired.size()));
        }
        const auto jobs = osp::decode_jobs_reply(reply);
        jobsTable->setRowCount(static_cast<int>(jobs.size()));
        int jr = 0;
        std::size_t queued = 0, running = 0, done = 0;
        for (const auto& j : jobs) {
            if (j.state == "queued" || j.state == "waiting-payload") ++queued;
            else if (j.state == "leased") ++running;
            else if (j.state == "done") ++done;
            jobsTable->setItem(jr, 0, new QTableWidgetItem(QString::fromStdString(j.job_id)));
            jobsTable->setItem(jr, 1, new QTableWidgetItem(QString::fromStdString(j.state)));
            jobsTable->setItem(jr, 2, new QTableWidgetItem(
                j.worker_id.empty() ? QStringLiteral("-") : QString::fromStdString(j.worker_id)));
            jobsTable->setItem(jr, 3, new QTableWidgetItem(
                j.result_status.empty()
                    ? QString()
                    : QStringLiteral("%1: %2").arg(QString::fromStdString(j.result_status),
                                                   QString::fromStdString(j.result_text))));
            ++jr;
        }
        fit_columns(jobsTable);
        jobsBox->setTitle(QStringLiteral("Jobs - %1 queued, %2 running, %3 done")
                              .arg(queued).arg(running).arg(done));
        const auto it_svc = reply.fields.find("service");
        compState->setText(
            QStringLiteral("<b>Connected</b> to %1 at %2 - <b>%3 remote client(s)</b> "
                           "connected, plus %4 other monitor(s) and this app. Updated %5.")
                .arg(it_svc != reply.fields.end()
                         ? QString::fromStdString(it_svc->second).toHtmlEscaped()
                         : QStringLiteral("coordinator"),
                     where.toHtmlEscaped())
                .arg(remote)
                .arg(monitors)
                .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"))));
        if (!*comp_connected) {
            statusBar->showMessage(QStringLiteral("Connected to computation server %1.").arg(where), 8000);
            set_comp_connected(true);
        }
    };
    QObject::connect(compConnectBtn, &QPushButton::clicked, [&] {
        if (compHost->text().trimmed().isEmpty() || compToken->text().isEmpty() ||
            compId->text().trimmed().isEmpty()) {
            report(compState, QStringLiteral("Enter host, token and client ID first."));
            return;
        }
        settings.setValue(QStringLiteral("compute/host"), compHost->text().trimmed());
        settings.setValue(QStringLiteral("compute/port"), compPort->value());
        settings.setValue(QStringLiteral("compute/client_id"), compId->text().trimmed());
        QApplication::setOverrideCursor(Qt::WaitCursor);
        refresh_compute();
        QApplication::restoreOverrideCursor();
    });
    // OSP-COMPUTE-05: always-on discovery listener. Coordinators fill the
    // "On this network" list (best LAN address first); runners fill the
    // Discovered table while not connected.
    struct HeardPeer {
        std::string address, caps, joined;
        int port{0};
        std::chrono::steady_clock::time_point seen{};
    };
    auto heard_mu = std::make_shared<std::mutex>();
    auto heard_servers = std::make_shared<std::map<std::string, HeardPeer>>();
    auto heard_runners = std::make_shared<std::map<std::string, HeardPeer>>();
    auto addr_rank = [](const std::string& ip) {
        if (ip.rfind("192.168.", 0) == 0) return 0;
        if (ip.rfind("10.", 0) == 0) return 1;
        if (ip.rfind("127.", 0) == 0) return 4;
        if (ip.rfind("172.", 0) == 0) {
            const int second = std::atoi(ip.c_str() + 4);
            if (second >= 16 && second <= 31) return 3;  // Hyper-V, WSL, Docker networks
        }
        return 2;
    };
    auto gui_listener = std::make_shared<osp::DiscoveryListener>(
        osp::DiscoveryListener::Config{},
        [heard_mu, heard_servers, heard_runners, addr_rank](const osp::DiscoveryAnnouncement& a,
                                                            const std::string& from) {
            std::lock_guard<std::mutex> l(*heard_mu);
            const auto now = std::chrono::steady_clock::now();
            if (a.kind == "server") {
                HeardPeer& p = (*heard_servers)[a.id];
                const bool stale = now - p.seen > std::chrono::seconds(20);
                if (p.address.empty() || stale || addr_rank(from) <= addr_rank(p.address)) p.address = from;
                p.port = a.port;
                p.seen = now;
            } else {
                HeardPeer& p = (*heard_runners)[a.id];
                p.address = from;
                p.caps = a.caps;
                p.joined = a.joined;
                p.seen = now;
            }
        });
    const bool listening = gui_listener->start();
    auto auto_filled = std::make_shared<bool>(false);
    auto auto_connect_tried = std::make_shared<bool>(false);
    auto refresh_heard = [&] {
        std::vector<std::pair<std::string, HeardPeer>> servers;
        std::vector<osp::DiscoveredRunner> runners;
        {
            std::lock_guard<std::mutex> l(*heard_mu);
            const auto now = std::chrono::steady_clock::now();
            for (const auto& [id, p] : *heard_servers)
                if (now - p.seen < std::chrono::seconds(30)) servers.emplace_back(id, p);
            for (const auto& [id, p] : *heard_runners) {
                const auto age = std::chrono::duration_cast<std::chrono::seconds>(now - p.seen).count();
                if (age < 60) runners.push_back({id, p.address, p.caps, p.joined, age});
            }
        }
        const QString keep = compServers->currentData().toString();
        compServers->blockSignals(true);
        compServers->clear();
        for (const auto& [id, p] : servers)
            compServers->addItem(QStringLiteral("%1 - %2:%3")
                                     .arg(QString::fromStdString(id), QString::fromStdString(p.address))
                                     .arg(p.port),
                                 QStringLiteral("%1:%2").arg(QString::fromStdString(p.address)).arg(p.port));
        // With a placeholder set, Qt 6 does not select the first item added.
        if (const int k = compServers->findData(keep); k >= 0) compServers->setCurrentIndex(k);
        else if (compServers->count() > 0) compServers->setCurrentIndex(0);
        compServers->blockSignals(false);
        if (!listening)
            compServers->setPlaceholderText(QStringLiteral("cannot listen on UDP 47811 (in use or blocked)"));
        else if (servers.empty())
            compServers->setPlaceholderText(QStringLiteral("no computation server heard yet"));
        // Fill host/port from the first coordinator heard, once, unless the
        // user already chose an address that is not the old default.
        if (!*auto_filled && !servers.empty() && !*comp_connected) {
            *auto_filled = true;
            const QString host = compHost->text().trimmed();
            if (host.isEmpty() || host == QStringLiteral("127.0.0.1") || host == QStringLiteral("localhost")) {
                compHost->setText(QString::fromStdString(servers.front().second.address));
                compPort->setValue(servers.front().second.port);
            }
        }
        if (!*comp_connected) fill_disc(runners, false);
        // Connect automatically once when a server is known and the token was
        // loaded from this computer.
        if (!*auto_connect_tried && !*comp_connected && !servers.empty() && !compToken->text().isEmpty()) {
            *auto_connect_tried = true;
            refresh_compute();
        }
    };
    auto heardTimer = new QTimer(&window);
    heardTimer->setInterval(2000);
    QObject::connect(heardTimer, &QTimer::timeout, [&] { refresh_heard(); });
    heardTimer->start();
    QObject::connect(compServers, &QComboBox::activated, [&](int index) {
        const QString v = compServers->itemData(index).toString();
        const int colon = v.lastIndexOf(QLatin1Char(':'));
        if (colon <= 0) return;
        compHost->setText(v.left(colon));
        compPort->setValue(v.mid(colon + 1).toInt());
    });
    QObject::connect(findServersBtn, &QPushButton::clicked, [&] {
        refresh_heard();
        report(compState, compServers->count() > 0
                              ? QStringLiteral("%1 computation server(s) on this network - choose one, then Connect.")
                                    .arg(compServers->count())
                              : QStringLiteral("No computation server announced itself yet (it must run with "
                                               "--announce, and UDP 47811 must be allowed)."));
    });
    // Token: load it from this computer when readable (never saved by the app).
    auto load_token_file = [&](const QString& path, bool quiet) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            if (!quiet)
                compTokenNote->setText(QStringLiteral("Cannot read %1 (only administrators can read the "
                                                      "coordinator's token).").arg(path));
            return false;
        }
        const QString token = QString::fromUtf8(f.readLine()).trimmed();
        if (token.isEmpty()) return false;
        compToken->setText(token);
        compTokenNote->setText(QStringLiteral("Token loaded from %1.").arg(QDir::toNativeSeparators(path)));
        return true;
    };
    {
        QStringList candidates;
        const QString env_file = qEnvironmentVariable("OSP_WORKER_TOKEN_FILE");
        if (!env_file.isEmpty()) candidates << env_file;
#ifdef _WIN32
        const QString pd = qEnvironmentVariable("ProgramData", QStringLiteral("C:\\ProgramData"));
        candidates << pd + QStringLiteral("\\OrganicSynthesisPlanner\\compute\\worker-token")
                   << pd + QStringLiteral("\\OrganicSynthesisPlanner\\runner\\worker-token");
#endif
        candidates << QDir::homePath() + QStringLiteral("/.config/osp/worker-token");
        bool loaded = false;
        if (const QString env_token = qEnvironmentVariable("OSP_WORKER_TOKEN"); !env_token.isEmpty()) {
            compToken->setText(env_token);
            compTokenNote->setText(QStringLiteral("Token taken from OSP_WORKER_TOKEN."));
            loaded = true;
        }
        for (const QString& c : candidates) {
            if (loaded) break;
            if (QFileInfo::exists(c)) {
                loaded = load_token_file(c, true);
                if (!loaded)
                    compTokenNote->setText(
                        QStringLiteral("This computer runs a coordinator, but its token (%1) is readable by "
                                       "administrators only. Use Token file... with a copy, or rerun "
                                       "install-compute-server.ps1 with -AllowUser <your account>.")
                            .arg(QDir::toNativeSeparators(c)));
            }
        }
    }
    QObject::connect(compTokenBtn, &QPushButton::clicked, [&] {
        const QString f = QFileDialog::getOpenFileName(&window, QStringLiteral("Join token file"));
        if (!f.isEmpty()) load_token_file(f, false);
    });
    // OSP-COMPUTE-06: pairing actions (need the coordinator token).
    auto pair_admin = [&](const std::map<std::string, std::string>& fields) {
        osp::WorkerTcpTransport::Config tc;
        tc.host = compHost->text().trimmed().toStdString();
        tc.port = compPort->value();
        tc.allow_remote = true;
        tc.io_timeout = std::chrono::seconds(3);
        osp::WorkerTcpTransport transport(tc);
        osp::WorkerMessage q;
        q.type = osp::MessageType::PairAdmin;
        q.token = compToken->text().toStdString();
        q.client_id = compId->text().trimmed().toStdString();
        for (const auto& [k, v] : fields) q.fields[k] = v;
        return transport.send(q);
    };
    auto reply_text = [](const osp::WorkerMessage& r) {
        auto it = r.fields.find("detail");
        return it != r.fields.end() ? QString::fromStdString(it->second) : QStringLiteral("no reply");
    };
    auto pending_action = [&](const char* action) {
        const int row = pendingTable->currentRow();
        if (row < 0 || !pendingTable->item(row, 0)) {
            report(compState, QStringLiteral("Select a join request first."));
            return;
        }
        const QString code = pendingTable->item(row, 0)->text();
        const QString who = pendingTable->item(row, 1) ? pendingTable->item(row, 1)->text() : QString();
        const auto r = pair_admin({{"action", action}, {"code", code.toStdString()}});
        if (r.type == osp::MessageType::Ack)
            report(compState, std::string(action) == "approve"
                                  ? QStringLiteral("Accepted %1 (%2) - it receives its own token and joins.").arg(who, code)
                                  : QStringLiteral("Rejected %1 (%2).").arg(who, code));
        else
            report(compState, QStringLiteral("Could not %1 %2: %3").arg(QString::fromLatin1(action), code, reply_text(r)));
        refresh_compute();
    };
    QObject::connect(acceptBtn, &QPushButton::clicked, [&] { pending_action("approve"); });
    QObject::connect(rejectBtn, &QPushButton::clicked, [&] { pending_action("reject"); });
    QObject::connect(addRunnerBtn, &QPushButton::clicked, [&] {
        const auto r = pair_admin({{"action", "pin"}});
        if (r.type != osp::MessageType::Ack) {
            report(compState, QStringLiteral("Could not create a PIN: %1").arg(reply_text(r)));
            return;
        }
        const QString pin = QString::fromStdString(r.fields.at("pin"));
        const int minutes = std::atoi(r.fields.at("expires_s").c_str()) / 60;
        QMessageBox box(&window);
        box.setWindowTitle(QStringLiteral("Add runner"));
        box.setTextFormat(Qt::RichText);
        box.setText(QStringLiteral("<p>Pairing PIN (one runner, valid %1 minutes):</p>"
                                   "<p style='font-size:20pt; font-weight:bold; letter-spacing:4px'>%2</p>"
                                   "<p>On the new computer:<br><code>osp_cli --runner --pair %2</code><br>"
                                   "or Docker: <code>-e OSP_PAIR_CODE=%2</code></p>"
                                   "<p>The runner finds this server on the network, pairs and keeps its own "
                                   "token.</p>")
                        .arg(minutes)
                        .arg(pin));
        box.exec();
    });
    QObject::connect(revokeBtn, &QPushButton::clicked, [&] {
        const int row = pairedTable->currentRow();
        if (row < 0 || !pairedTable->item(row, 0)) {
            report(compState, QStringLiteral("Select a paired runner first."));
            return;
        }
        const QString id = pairedTable->item(row, 0)->text();
        if (QMessageBox::question(&window, QStringLiteral("Revoke runner"),
                                  QStringLiteral("Withdraw %1's token? It will have to pair again.").arg(id)) !=
            QMessageBox::Yes)
            return;
        const auto r = pair_admin({{"action", "revoke"}, {"runner_id", id.toStdString()}});
        report(compState, r.type == osp::MessageType::Ack
                              ? QStringLiteral("Revoked %1.").arg(id)
                              : QStringLiteral("Could not revoke %1: %2").arg(id, reply_text(r)));
        refresh_compute();
    });
    QObject::connect(compDisconnectBtn, &QPushButton::clicked, [&] {
        set_comp_connected(false);
        discTable->setRowCount(0);
        poolTable->setRowCount(0);
        pendingTable->setRowCount(0);
        pairedTable->setRowCount(0);
        *auto_connect_tried = true;  // no automatic reconnect after an explicit Disconnect
        clientsTable->setRowCount(0);
        jobsTable->setRowCount(0);
        report(compState, QStringLiteral("Disconnected."));
    });
    QObject::connect(compAuto, &QCheckBox::toggled, [&](bool on) {
        if (on && *comp_connected)
            compTimer->start();
        else
            compTimer->stop();
    });
    QObject::connect(compTimer, &QTimer::timeout, [&] { refresh_compute(); });
    auto job_counter = std::make_shared<int>(0);
    QObject::connect(jobSubmitBtn, &QPushButton::clicked, [&] {
        osp::CalcRequest req;
        const QString eng = jobEngine->currentText();
        req.engine = eng == QStringLiteral("tblite") ? osp::EngineKind::Tblite
                     : eng == QStringLiteral("cp2k") ? osp::EngineKind::Cp2k
                     : eng == QStringLiteral("psi4") ? osp::EngineKind::Psi4
                     : eng == QStringLiteral("pyscf") ? osp::EngineKind::Pyscf
                                                     : osp::EngineKind::Xtb;
        req.method = jobMethod->text().trimmed().toStdString();
        req.charge_spin = "0 / singlet";
        req.solvent_model = "gas";
        for (const QString& sp : jobSpecies->text().split(QLatin1Char(','), Qt::SkipEmptyParts))
            req.species_ids.push_back(sp.trimmed().toStdString());
        const std::string job_id =
            "gui-" + QDateTime::currentDateTime().toString(QStringLiteral("HHmmss")).toStdString() +
            "-" + std::to_string(++*job_counter);
        req.request_id = job_id + "-req";
        osp::CalcRequest check = req;
        if (jobDivide->isChecked() && !check.species_ids.empty())
            check.species_ids = {check.species_ids.front()};  // per-species limit applies per part
        const auto issues = osp::validate_worker_calc(check);
        if (!issues.empty()) {
            report(jobStatus, QStringLiteral("Not allowlisted: %1: %2")
                                  .arg(QString::fromStdString(issues.front().field),
                                       QString::fromStdString(issues.front().message)));
            return;
        }
        osp::WorkerTcpTransport::Config tc;
        tc.host = compHost->text().trimmed().toStdString();
        tc.port = compPort->value();
        tc.allow_remote = true;
        tc.io_timeout = std::chrono::seconds(2);
        osp::WorkerTcpTransport transport(tc);
        osp::WorkerClient client(
            [&transport](const osp::WorkerMessage& m) { return transport.send(m); },
            compToken->text().toStdString(), compId->text().trimmed().toStdString());
        const bool divide = jobDivide->isChecked();
        const auto r = divide ? client.submit_divided(job_id, req, 0) : client.submit_inline(job_id, req, 0);
        if (r.type == osp::MessageType::Ack) {
            if (divide)
                report(jobStatus, QStringLiteral("Submitted %1 divided into %2 part(s) by runner speed: %3")
                                      .arg(QString::fromStdString(job_id),
                                           QString::fromStdString(r.fields.count("parts") ? r.fields.at("parts") : "?"),
                                           QString::fromStdString(r.fields.count("plan") ? r.fields.at("plan") : "")));
            else
                report(jobStatus, QStringLiteral("Submitted %1 - a joined worker will "
                                                 "claim it.").arg(QString::fromStdString(job_id)));
            refresh_compute();
        } else {
            auto it = r.fields.find("Detail");
            if (it == r.fields.end()) it = r.fields.find("detail");
            report(jobStatus, QStringLiteral("Submit rejected: %1")
                                  .arg(it != r.fields.end() ? QString::fromStdString(it->second)
                                                            : QStringLiteral("no detail")));
        }
    });

    // ---- reactions (OSP-RXN-01) ----
    std::shared_ptr<osp::ReactionDb> rxn_db;
    auto rxn_future = std::make_shared<std::future<std::pair<std::shared_ptr<osp::ReactionDb>, std::string>>>();
    auto rxn_rows = std::make_shared<std::vector<osp::ReactionRecord>>();
    std::vector<osp::TransformationSummary> rxn_trans;
    auto rxn_target_mask = std::make_shared<std::uint64_t>(0);
    auto rxn_candidates = [&]() {
        const QString exe_dir = QCoreApplication::applicationDirPath();
        std::vector<std::string> c;
        const QString saved = settings.value(QStringLiteral("reactions/db_path")).toString();
        if (!saved.isEmpty()) c.push_back(saved.toStdString());
        c.push_back((exe_dir + QStringLiteral("/../share/osp/ord_reactions.sqlite")).toStdString());
        c.push_back((exe_dir + QStringLiteral("/ord_reactions.sqlite")).toStdString());
        return c;
    };
    auto rxn_fill_group_lists = [&]() {
        for (QListWidget* list : {rxnFormedList, rxnConsumedList, rxnProductList}) {
            list->clear();
            if (!rxn_db) continue;
            for (const auto& g : rxn_db->groups()) {
                auto* item = new QListWidgetItem(QString::fromStdString(g.label));
                item->setData(Qt::UserRole, g.bit);
                item->setToolTip(QString::fromStdString(g.smarts));
                item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                item->setCheckState(Qt::Unchecked);
                list->addItem(item);
            }
        }
    };
    auto rxn_start_load = [&](const std::string& path) {
        rxnStatus->setText(QStringLiteral("Loading the reaction database..."));
        *rxn_future = std::async(std::launch::async, [path] {
            std::string err;
            std::shared_ptr<osp::ReactionDb> db(osp::ReactionDb::open(path, err).release());
            return std::make_pair(db, err);
        });
    };
    auto rxn_timer = new QTimer(&window);
    rxn_timer->setInterval(200);
    QObject::connect(rxn_timer, &QTimer::timeout, [&] {
        if (!rxn_future->valid() ||
            rxn_future->wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        rxn_timer->stop();
        auto [db, err] = rxn_future->get();
        rxn_db = db;
        if (!rxn_db) {
            rxnStatus->setText(QStringLiteral("No reaction database loaded: %1. Use Open database... "
                                              "to choose ord_reactions.sqlite.")
                                   .arg(QString::fromStdString(err)));
        } else {
            const auto& m = rxn_db->meta();
            auto meta = [&](const char* k) {
                const auto it = m.find(k);
                return it == m.end() ? QString() : QString::fromStdString(it->second);
            };
            rxnStatus->setText(
                QStringLiteral("<b>%1 reactions</b> (%2 transformations) from %3, %4 - index ready "
                               "in %5 s.")
                    .arg(QLocale().toString(static_cast<qlonglong>(rxn_db->reaction_count())))
                    .arg(QLocale().toString(static_cast<qlonglong>(rxn_db->transformation_count())))
                    .arg(meta("source"), meta("license"))
                    .arg(rxn_db->load_milliseconds() / 1000.0, 0, 'f', 1));
        }
        rxn_fill_group_lists();
    });
    {
        const std::string path = osp::find_reaction_db(rxn_candidates());
        if (path.empty()) {
            rxnStatus->setText(QStringLiteral("No reaction database found. Use Open database... to "
                                              "choose ord_reactions.sqlite (or set OSP_REACTION_DB)."));
        } else {
            rxn_start_load(path);
            rxn_timer->start();
        }
    }
    QObject::connect(rxnOpenBtn, &QPushButton::clicked, [&] {
        const QString path = QFileDialog::getOpenFileName(
            &window, QStringLiteral("Open the ORD reaction database"), QString(),
            QStringLiteral("Reaction database (*.sqlite)"));
        if (path.isEmpty()) return;
        settings.setValue(QStringLiteral("reactions/db_path"), path);
        rxn_start_load(path.toStdString());
        rxn_timer->start();
    });
    auto rxn_show_rows = [&](const std::vector<osp::ReactionRecord>& rows, const QString& info) {
        *rxn_rows = rows;
        rxnResultInfo->setText(info);
        rxnTable->clearContents();
        rxnTable->setRowCount(static_cast<int>(rows.size()));
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            const auto& r = rows[static_cast<std::size_t>(i)];
            rxnTable->setItem(i, 0, new QTableWidgetItem(
                r.yield ? QStringLiteral("%1 %").arg(*r.yield, 0, 'f', 0) : QStringLiteral("-")));
            rxnTable->setItem(i, 1, new QTableWidgetItem(QString::fromStdString(r.reactants)));
            rxnTable->setItem(i, 2, new QTableWidgetItem(QString::fromStdString(r.product)));
            rxnTable->setItem(i, 3, new QTableWidgetItem(QString::fromStdString(r.agents).left(80)));
            rxnTable->setItem(i, 4, new QTableWidgetItem(QString::fromStdString(
                rxn_db->describe_change(r.fg_gain, r.fg_loss))));
            rxnTable->setItem(i, 5, new QTableWidgetItem(QString::number(r.n_records)));
            rxnTable->setItem(i, 6, new QTableWidgetItem(
                r.temp_c ? QStringLiteral("%1 C").arg(*r.temp_c, 0, 'f', 0) : QString()));
            rxnTable->setItem(i, 7, new QTableWidgetItem(
                QString::fromStdString(r.source.empty() ? r.dataset : r.source)));
            for (int col = 1; col <= 3; ++col)
                rxnTable->item(i, col)->setToolTip(rxnTable->item(i, col)->text());
        }
        fit_columns(rxnTable);
        for (int col : {1, 2, 3})
            rxnTable->setColumnWidth(col, std::min(rxnTable->columnWidth(col), 320));
    };
    auto rxn_ready = [&]() {
        if (rxn_db) return true;
        rxnResultInfo->setText(QStringLiteral("The reaction database is not loaded yet."));
        return false;
    };
    QObject::connect(rxnSearchBtn, &QPushButton::clicked, [&] {
        if (!rxn_ready()) return;
        osp::ReactionQuery q;
        auto checked = [](QListWidget* l) {
            std::uint64_t m = 0;
            for (int i = 0; i < l->count(); ++i)
                if (l->item(i)->checkState() == Qt::Checked)
                    m |= std::uint64_t{1} << l->item(i)->data(Qt::UserRole).toInt();
            return m;
        };
        q.gain_all = checked(rxnFormedList);
        q.loss_all = checked(rxnConsumedList);
        q.product_has = checked(rxnProductList);
        if (rxnMinYield->value() > 0) q.min_yield = rxnMinYield->value();
        q.sort = rxnSortBox->currentIndex() == 1 ? osp::ReactionQuery::Sort::Records
                                                 : osp::ReactionQuery::Sort::Yield;
        q.limit = 200;
        if (q.gain_all == 0 && q.loss_all == 0 && q.product_has == 0) {
            rxnResultInfo->setText(QStringLiteral("Tick at least one functional group."));
            return;
        }
        const auto res = rxn_db->search(q);
        rxn_show_rows(res.hits,
                      QStringLiteral("<b>%1 reactions</b> match (%2: %3) - searched in %4 ms; "
                                     "showing the first %5.")
                          .arg(QLocale().toString(static_cast<qlonglong>(res.matched)))
                          .arg(QStringLiteral("change"),
                               QString::fromStdString(rxn_db->describe_change(q.gain_all, q.loss_all)))
                          .arg(res.milliseconds, 0, 'f', 1)
                          .arg(res.hits.size()));
    });
    QObject::connect(rxnClearBtn, &QPushButton::clicked, [&] {
        for (QListWidget* l : {rxnFormedList, rxnConsumedList, rxnProductList})
            for (int i = 0; i < l->count(); ++i) l->item(i)->setCheckState(Qt::Unchecked);
        rxnMinYield->setValue(0);
    });
    QObject::connect(rxnTargetBtn, &QPushButton::clicked, [&] {
        if (!rxn_ready()) return;
        const int sel = rxnTargetBox->currentIndex();
        if (sel < 0 || static_cast<std::size_t>(sel) >= wb.size()) {
            rxnTargetInfo->setText(QStringLiteral("Add or choose a molecule in the Molecules tab first."));
            return;
        }
        std::string detail;
        const auto smiles = wb.encode_entry(static_cast<std::size_t>(sel), osp::StructureFormat::Smiles,
                                            detail);
        if (!smiles) {
            rxnTargetInfo->setText(QStringLiteral("Could not write this molecule as SMILES: %1")
                                       .arg(QString::fromStdString(detail)));
            return;
        }
        const auto target = osp::perceive_target(*rxn_db, *smiles);
        if (!target) {
            rxnTargetInfo->setText(QStringLiteral("Could not read the target's functional groups (this "
                                                  "needs the RDKit build)."));
            return;
        }
        const auto exact = rxn_db->by_product(target->canonical_smiles, 50);
        rxn_trans = rxn_db->transformations_forming(target->mask, 100);
        *rxn_target_mask = target->mask;
        rxnTargetInfo->setText(
            QStringLiteral("<b>%1</b><br>Functional groups: %2<br>%3 reaction(s) in ORD make exactly "
                           "this product%4. %5 transformation(s) form groups this target has - select "
                           "one for examples.")
                .arg(QString::fromStdString(target->canonical_smiles).toHtmlEscaped(),
                     QString::fromStdString(rxn_db->describe_mask(target->mask)).toHtmlEscaped())
                .arg(exact.size())
                .arg(exact.empty() ? QString() : QStringLiteral(" (shown below)"))
                .arg(rxn_trans.size()));
        rxnTransTable->clearContents();
        rxnTransTable->setRowCount(static_cast<int>(rxn_trans.size()));
        for (int i = 0; i < static_cast<int>(rxn_trans.size()); ++i) {
            const auto& t = rxn_trans[static_cast<std::size_t>(i)];
            rxnTransTable->setItem(i, 0, new QTableWidgetItem(QString::fromStdString(
                rxn_db->describe_change(t.fg_gain, t.fg_loss))));
            rxnTransTable->setItem(i, 1, new QTableWidgetItem(
                QLocale().toString(static_cast<qlonglong>(t.n_reactions))));
            rxnTransTable->setItem(i, 2, new QTableWidgetItem(
                t.median_yield ? QStringLiteral("%1 %").arg(*t.median_yield, 0, 'f', 0) : QStringLiteral("-")));
            rxnTransTable->setItem(i, 3, new QTableWidgetItem(
                t.best_yield ? QStringLiteral("%1 %").arg(*t.best_yield, 0, 'f', 0) : QStringLiteral("-")));
            rxnTransTable->setItem(i, 4, new QTableWidgetItem(QString::number(t.score, 'f', 2)));
        }
        fit_columns(rxnTransTable);
        rxn_show_rows(exact, exact.empty()
                                 ? QStringLiteral("No ORD reaction makes exactly this product; see the "
                                                  "transformations above.")
                                 : QStringLiteral("<b>%1 reaction(s)</b> that make exactly this product.")
                                       .arg(exact.size()));
    });
    QObject::connect(rxnTransTable, &QTableWidget::cellClicked, [&](int row, int) {
        if (!rxn_db || row < 0 || static_cast<std::size_t>(row) >= rxn_trans.size()) return;
        const auto& t = rxn_trans[static_cast<std::size_t>(row)];
        const auto res = rxn_db->examples_for(t, *rxn_target_mask, 200);
        rxn_show_rows(res.hits,
                      QStringLiteral("Examples of <b>%1</b>: %2 of its %3 reactions have products that "
                                     "also carry the target's other groups (best yields first, %4 ms).")
                          .arg(QString::fromStdString(rxn_db->describe_change(t.fg_gain, t.fg_loss))
                                   .toHtmlEscaped())
                          .arg(QLocale().toString(static_cast<qlonglong>(res.matched)))
                          .arg(QLocale().toString(static_cast<qlonglong>(t.n_reactions)))
                          .arg(res.milliseconds, 0, 'f', 1));
    });
    QObject::connect(rxnCopyBtn, &QPushButton::clicked, [&] {
        const int row = rxnTable->currentRow();
        if (row < 0 || static_cast<std::size_t>(row) >= rxn_rows->size()) return;
        const auto& r = (*rxn_rows)[static_cast<std::size_t>(row)];
        QGuiApplication::clipboard()->setText(QString::fromStdString(r.reactants + ">" + r.agents +
                                                                     ">" + r.product));
        statusBar->showMessage(QStringLiteral("Reaction SMILES copied."), 5000);
    });
    QObject::connect(rxnAddBtn, &QPushButton::clicked, [&] {
        const int row = rxnTable->currentRow();
        if (row < 0 || static_cast<std::size_t>(row) >= rxn_rows->size()) {
            rxnResultInfo->setText(QStringLiteral("Select a reaction first."));
            return;
        }
        const auto& r = (*rxn_rows)[static_cast<std::size_t>(row)];
        int added = 0;
        std::size_t start = 0;
        while (start <= r.reactants.size()) {
            const std::size_t dot = r.reactants.find('.', start);
            const std::string part = r.reactants.substr(
                start, dot == std::string::npos ? std::string::npos : dot - start);
            if (!part.empty() &&
                wb.add_from_structure(part, osp::StructureFormat::Smiles, "ord:" + r.ord_id) ==
                    osp::DecodeStatus::Ok)
                ++added;
            if (dot == std::string::npos) break;
            start = dot + 1;
        }
        wbRefresh();
        statusBar->showMessage(QStringLiteral("Added %1 reactant(s) to the workbench.").arg(added), 8000);
    });

    // =====================================================================
    // OSP-ENGINE-06: Calculations tab - research engines (PySCF, tblite)
    // with every parameter editable, presets, and a run history for
    // comparing methods and settings.
    // =====================================================================
    auto* calcTab = new QWidget();
    auto* calcLayout = new QVBoxLayout(calcTab);
    auto* calcTop = new QHBoxLayout();
    auto* calcMolBox = new QComboBox();
    calcMolBox->setMinimumWidth(220);
    auto* calcGeomBox = new QComboBox();
    calcGeomBox->addItem(QStringLiteral("xtb geometry from Drawing (else force field)"));
    calcGeomBox->addItem(QStringLiteral("Force-field geometry"));
    calcGeomBox->addItem(QStringLiteral("XYZ (file or earlier run)"));
    calcGeomBox->setToolTip(QStringLiteral(
        "Coordinates for the calculation. The xtb geometry is the one optimised with Done on the "
        "Drawing tab (if the drawing has not changed since)."));
    auto* calcXyzBtn = new QPushButton(QStringLiteral("Load XYZ..."));
    auto* calcOverride = new QCheckBox(QStringLiteral("Set charge/multiplicity"));
    calcOverride->setToolTip(QStringLiteral(
        "Off: charge from the formal charges and multiplicity from the electron count "
        "(XYZ input: neutral singlet)."));
    auto* calcCharge = new QSpinBox();
    calcCharge->setRange(-10, 10);
    auto* calcMult = new QSpinBox();
    calcMult->setRange(1, 11);
    calcCharge->setEnabled(false);
    calcMult->setEnabled(false);
    calcTop->addWidget(new QLabel(QStringLiteral("Molecule:")));
    calcTop->addWidget(calcMolBox, 1);
    calcTop->addWidget(new QLabel(QStringLiteral("Geometry:")));
    calcTop->addWidget(calcGeomBox);
    calcTop->addWidget(calcXyzBtn);
    calcTop->addWidget(calcOverride);
    calcTop->addWidget(new QLabel(QStringLiteral("Charge")));
    calcTop->addWidget(calcCharge);
    calcTop->addWidget(new QLabel(QStringLiteral("Mult.")));
    calcTop->addWidget(calcMult);
    calcLayout->addLayout(calcTop);
    auto* calcEngRow = new QHBoxLayout();
    auto* calcEngine = new QComboBox();
    calcEngine->addItem(QStringLiteral("PySCF - ab initio / DFT"), QStringLiteral("pyscf"));
    calcEngine->addItem(QStringLiteral("tblite - xTB with solvent models"), QStringLiteral("tblite"));
    auto* calcProgStatus = make_status();
    auto* calcProgBtn = new QPushButton(QStringLiteral("Program..."));
    calcEngRow->addWidget(new QLabel(QStringLiteral("Engine:")));
    calcEngRow->addWidget(calcEngine);
    calcEngRow->addWidget(calcProgStatus, 1);
    calcEngRow->addWidget(calcProgBtn);
    calcLayout->addLayout(calcEngRow);

    auto* calcSplit = new QSplitter(Qt::Horizontal);
    auto* calcParamBox = new QGroupBox(QStringLiteral("Parameters"));
    auto* calcParamLayout = new QVBoxLayout(calcParamBox);
    auto* calcPresetRow = new QHBoxLayout();
    auto* calcPresetBox = new QComboBox();
    calcPresetBox->setMinimumWidth(180);
    calcPresetBox->setToolTip(QStringLiteral("Load a saved or built-in parameter set"));
    auto* calcPresetSave = new QPushButton(QStringLiteral("Save preset..."));
    auto* calcPresetDel = new QPushButton(QStringLiteral("Delete"));
    auto* calcReset = new QPushButton(QStringLiteral("Defaults"));
    calcPresetRow->addWidget(calcPresetBox, 1);
    calcPresetRow->addWidget(calcPresetSave);
    calcPresetRow->addWidget(calcPresetDel);
    calcPresetRow->addWidget(calcReset);
    calcParamLayout->addLayout(calcPresetRow);
    auto* calcScroll = new QScrollArea();
    calcScroll->setWidgetResizable(true);
    calcParamLayout->addWidget(calcScroll, 1);
    auto* calcRunRow = new QHBoxLayout();
    auto* calcRunBtn = new QPushButton(QStringLiteral("Run calculation"));
    auto* calcRunStatus = make_status();
    calcRunRow->addWidget(calcRunBtn);
    calcRunRow->addWidget(calcRunStatus, 1);
    calcParamLayout->addLayout(calcRunRow);
    calcSplit->addWidget(calcParamBox);

    auto* calcResBox = new QGroupBox(QStringLiteral("Runs"));
    auto* calcResLayout = new QVBoxLayout(calcResBox);
    auto* calcTable = make_table({QStringLiteral("#"), QStringLiteral("Engine"),
                                  QStringLiteral("Molecule"), QStringLiteral("Settings"),
                                  QStringLiteral("Energy (Eh)"), QStringLiteral("Solvation (kJ/mol)"),
                                  QStringLiteral("Gap (eV)"), QStringLiteral("Dipole (D)"),
                                  QStringLiteral("SCF"), QStringLiteral("Time (s)"),
                                  QStringLiteral("Status")});
    calcResLayout->addWidget(calcTable, 2);
    auto* calcDetail = new QTextEdit();
    calcDetail->setReadOnly(true);
    calcDetail->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    calcResLayout->addWidget(calcDetail, 3);
    auto* calcResRow = new QHBoxLayout();
    auto* calcCopyBtn = new QPushButton(QStringLiteral("Copy result"));
    auto* calcCopyParamsBtn = new QPushButton(QStringLiteral("Copy settings (JSON)"));
    auto* calcUseGeomBtn = new QPushButton(QStringLiteral("Use optimised geometry"));
    calcUseGeomBtn->setToolTip(QStringLiteral(
        "Take the geometry from the selected PySCF optimisation as the XYZ input, e.g. to run a "
        "single point at a higher level"));
    auto* calcCsvBtn = new QPushButton(QStringLiteral("Export CSV..."));
    auto* calcClearBtn = new QPushButton(QStringLiteral("Clear runs"));
    for (QPushButton* b : {calcCopyBtn, calcCopyParamsBtn, calcUseGeomBtn, calcCsvBtn, calcClearBtn})
        calcResRow->addWidget(b);
    calcResRow->addStretch();
    calcResLayout->addLayout(calcResRow);
    calcSplit->addWidget(calcResBox);
    calcSplit->setStretchFactor(0, 2);
    calcSplit->setStretchFactor(1, 3);
    calcLayout->addWidget(calcSplit, 1);
    calcLayout->addWidget(make_note(QStringLiteral(
        "PySCF (Apache-2.0) and tblite (LGPL-3.0) run as separate programs; every result records "
        "the full parameter set that produced it. PySCF has no Windows builds - on Windows choose a "
        "Python inside WSL (Program..., e.g. wsl:Debian:/home/you/osp-pyscf/bin/python) or run it "
        "on a Linux computer.")));
    tabs->insertTab(tabs->indexOf(drawTab) + 1, calcTab, QStringLiteral("Calculations"));

    // ---- Calculations state and logic ----
    struct CalcRun {
        osp::ResearchResult result;
        QString molecule;
    };
    auto calc_runs = std::make_shared<std::vector<CalcRun>>();
    auto calc_future = std::make_shared<std::future<osp::ResearchResult>>();
    auto calc_probe = std::make_shared<std::future<std::pair<bool, std::string>>>();
    auto calc_pending_label = std::make_shared<QString>();
    auto calc_clock = std::make_shared<QElapsedTimer>();
    auto calc_xyz = std::make_shared<std::pair<std::string, QString>>();  // text, label
    std::map<std::string, QWidget*> calc_widgets;
    osp::ResearchRunOptions calc_pyscf, calc_tblite;
    {
        const QString exe_dir = QCoreApplication::applicationDirPath();
        calc_pyscf.runner_script =
            osp::locate_pyscf_runner(
                {(exe_dir + QStringLiteral("/../share/osp/engines/osp_pyscf_runner.py")).toStdString(),
                 OSP_PYSCF_RUNNER_SOURCE})
                .value_or("");
        calc_pyscf.program =
            osp::locate_pyscf_python(
                settings.value(QStringLiteral("research/pyscf_python")).toString().toStdString())
                .value_or(osp::locate_pyscf_python().value_or(""));
        calc_tblite.program =
            osp::locate_tblite(settings.value(QStringLiteral("research/tblite")).toString().toStdString(),
                               gui_xtb.xtb_path)
                .value_or(osp::locate_tblite({}, gui_xtb.xtb_path).value_or(""));
        const int threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency() / 2));
        for (auto* o : {&calc_pyscf, &calc_tblite}) {
            o->scratch_root = osp::default_xtb_scratch_root();
            o->threads = threads;
            o->timeout_ms = 6LL * 3600 * 1000;
        }
    }
    auto calc_engine = [calcEngine] { return calcEngine->currentData().toString().toStdString(); };
    auto calc_opts = [&]() -> osp::ResearchRunOptions& {
        return calc_engine() == "pyscf" ? calc_pyscf : calc_tblite;
    };
    // Built-in starting points for common levels of theory.
    auto calc_builtin_presets = [](const std::string& engine) {
        std::vector<std::pair<QString, osp::ParamSet>> v;
        if (engine == "pyscf") {
            v = {{QStringLiteral("HF/STO-3G (quick test)"), {{"method", "HF"}, {"basis", "sto-3g"}}},
                 {QStringLiteral("B3LYP-D3(BJ)/def2-SVP"), {{"xc", "B3LYP"}, {"dispersion", "d3bj"}}},
                 {QStringLiteral("PBE0-D3(BJ)/def2-TZVP, RI"),
                  {{"xc", "PBE0"}, {"dispersion", "d3bj"}, {"basis", "def2-TZVP"}, {"density_fit", "true"}}},
                 {QStringLiteral("wB97X-D3(BJ)/def2-TZVP, RI"),
                  {{"xc", "wB97X-D3BJ"}, {"basis", "def2-TZVP"}, {"density_fit", "true"}}},
                 {QStringLiteral("MP2/cc-pVTZ, RI"),
                  {{"method", "MP2"}, {"basis", "cc-pVTZ"}, {"density_fit", "true"}}},
                 {QStringLiteral("CCSD(T)/cc-pVDZ"), {{"method", "CCSD(T)"}, {"basis", "cc-pVDZ"}}},
                 {QStringLiteral("B3LYP/def2-SVP, SMD water"),
                  {{"solvent_model", "SMD"}, {"solvent", "water"}}}};
        } else {
            v = {{QStringLiteral("GFN2, gas phase"), {}},
                 {QStringLiteral("GFN2, ALPB water"), {{"solvation", "alpb"}, {"solvent", "water"}}},
                 {QStringLiteral("GFN2, GBSA methanol"), {{"solvation", "gbsa"}, {"solvent", "methanol"}}},
                 {QStringLiteral("GFN2, CPCM (eps 20)"),
                  {{"solvation", "cpcm"}, {"solvent", "custom"}, {"solvent_eps", "20"}}},
                 {QStringLiteral("GFN1, ALPB DMSO"),
                  {{"method", "gfn1"}, {"solvation", "alpb"}, {"solvent", "dmso"}}}};
        }
        return v;
    };
    auto calc_read_params = [&] {
        osp::ParamSet p;
        for (const auto& [key, w] : calc_widgets) {
            if (auto* cb = qobject_cast<QComboBox*>(w)) p[key] = cb->currentText().toStdString();
            else if (auto* ch = qobject_cast<QCheckBox*>(w)) p[key] = ch->isChecked() ? "true" : "false";
            else if (auto* sb = qobject_cast<QSpinBox*>(w)) p[key] = std::to_string(sb->value());
            else if (auto* le = qobject_cast<QLineEdit*>(w)) p[key] = le->text().trimmed().toStdString();
        }
        return p;
    };
    auto calc_write_params = [&](const osp::ParamSet& given) {
        const auto* info = osp::research_engine_info(calc_engine());
        const osp::ParamSet p = osp::complete_params(*info, given);
        for (const auto& [key, w] : calc_widgets) {
            const QString v = QString::fromStdString(p.at(key));
            if (auto* cb = qobject_cast<QComboBox*>(w)) cb->setCurrentText(v);
            else if (auto* ch = qobject_cast<QCheckBox*>(w)) ch->setChecked(v == QStringLiteral("true"));
            else if (auto* sb = qobject_cast<QSpinBox*>(w)) sb->setValue(v.toInt());
            else if (auto* le = qobject_cast<QLineEdit*>(w)) le->setText(v);
        }
    };
    auto calc_fill_presets = [&] {
        calcPresetBox->blockSignals(true);
        calcPresetBox->clear();
        calcPresetBox->addItem(QStringLiteral("Presets..."));
        for (const auto& [name, p] : calc_builtin_presets(calc_engine()))
            calcPresetBox->addItem(name + QStringLiteral("  [built-in]"), QStringLiteral("b:") + name);
        settings.beginGroup(QStringLiteral("research/presets/") + QString::fromStdString(calc_engine()));
        for (const QString& name : settings.childKeys())
            calcPresetBox->addItem(name, QStringLiteral("u:") + name);
        settings.endGroup();
        calcPresetBox->blockSignals(false);
    };
    auto calc_build_form = [&] {
        const auto* info = osp::research_engine_info(calc_engine());
        calc_widgets.clear();
        auto* host = new QWidget();
        auto* v = new QVBoxLayout(host);
        std::map<std::string, QFormLayout*> forms;
        for (const auto& p : info->params) {
            auto it = forms.find(p.group);
            if (it == forms.end()) {
                auto* gb = new QGroupBox(QString::fromStdString(p.group));
                it = forms.emplace(p.group, new QFormLayout(gb)).first;
                v->addWidget(gb);
            }
            QString tip = QString::fromStdString(p.help);
            if (p.type == osp::ParamType::Integer || p.type == osp::ParamType::Real)
                tip += QStringLiteral(" [%1 .. %2]").arg(p.min).arg(p.max);
            tip += QStringLiteral("\nkey: %1").arg(QString::fromStdString(p.key));
            QWidget* editor = nullptr;
            QWidget* shown = nullptr;
            if (p.type == osp::ParamType::Choice) {
                auto* cb = new QComboBox();
                for (const auto& c : p.choices) cb->addItem(QString::fromStdString(c));
                editor = shown = cb;
            } else if (p.type == osp::ParamType::Bool) {
                editor = shown = new QCheckBox();
            } else if (p.type == osp::ParamType::Integer && !p.optional) {
                auto* sb = new QSpinBox();
                sb->setRange(static_cast<int>(p.min), static_cast<int>(p.max));
                editor = shown = sb;
            } else {
                auto* le = new QLineEdit();
                if (p.optional) le->setPlaceholderText(QStringLiteral("program default"));
                editor = le;
                shown = le;
                if (p.type == osp::ParamType::Path) {
                    auto* row = new QWidget();
                    auto* h = new QHBoxLayout(row);
                    h->setContentsMargins(0, 0, 0, 0);
                    auto* browse = new QPushButton(QStringLiteral("..."));
                    h->addWidget(le, 1);
                    h->addWidget(browse);
                    QObject::connect(browse, &QPushButton::clicked, [le, &window] {
                        const QString f = QFileDialog::getOpenFileName(
                            &window, QStringLiteral("Parameter file"), QString(),
                            QStringLiteral("tblite parameters (*.toml)"));
                        if (!f.isEmpty()) le->setText(QDir::toNativeSeparators(f));
                    });
                    shown = row;
                }
            }
            editor->setToolTip(tip);
            auto* label = new QLabel(QString::fromStdString(p.label));
            label->setToolTip(tip);
            it->second->addRow(label, shown);
            calc_widgets[p.key] = editor;
        }
        v->addStretch();
        calcScroll->setWidget(host);
        // Last settings used with this engine, else defaults.
        osp::ParamSet last;
        const QString saved =
            settings.value(QStringLiteral("research/last/") + QString::fromStdString(calc_engine()))
                .toString();
        std::string err;
        if (!saved.isEmpty())
            if (auto p = osp::params_from_json(saved.toStdString(), err)) last = *p;
        calc_write_params(last);
        calc_fill_presets();
    };
    auto calc_start_probe = [&] {
        const osp::ResearchRunOptions o = calc_opts();
        const std::string engine = calc_engine();
        calcProgStatus->setText(QStringLiteral("Checking %1...")
                                    .arg(engine == "pyscf" ? QStringLiteral("PySCF") : QStringLiteral("tblite")));
        *calc_probe = std::async(std::launch::async, [o, engine] {
            bool ok = false;
            std::string s = engine == "pyscf" ? osp::probe_pyscf(o, &ok) : osp::probe_tblite(o, &ok);
            return std::make_pair(ok, s);
        });
    };
    auto calc_refresh_molecules = [&] {
        const int keep = calcMolBox->currentIndex();
        calcMolBox->blockSignals(true);
        calcMolBox->clear();
        for (const auto& e : wb.entries())
            calcMolBox->addItem(QStringLiteral("%1  -  %2").arg(QString::fromStdString(e.molecule.id),
                                                               QString::fromStdString(e.molecule.name)));
        if (keep >= 0 && keep < calcMolBox->count()) calcMolBox->setCurrentIndex(keep);
        calcMolBox->blockSignals(false);
    };
    auto calc_show_run = [&](int row) {
        if (row < 0 || row >= static_cast<int>(calc_runs->size())) {
            calcDetail->clear();
            return;
        }
        const auto& run = (*calc_runs)[static_cast<std::size_t>(row)];
        calcDetail->setPlainText(QStringLiteral("Run %1 - %2\n").arg(row + 1).arg(run.molecule) +
                                 QString::fromStdString(osp::format_research_result(run.result)));
        calcUseGeomBtn->setEnabled(!run.result.optimised_xyz.empty());
    };
    auto calc_add_row = [&](const CalcRun& run) {
        const int r = calcTable->rowCount();
        calcTable->insertRow(r);
        const auto& res = run.result;
        const auto* info = osp::research_engine_info(res.engine);
        auto num = [](const std::optional<double>& v, int prec) {
            return v ? QString::number(*v, 'f', prec) : QString();
        };
        std::optional<double> gap;
        if (res.homo_ev && res.lumo_ev) gap = *res.lumo_ev - *res.homo_ev;
        const QStringList cells = {
            QString::number(r + 1),
            info ? QString::fromStdString(info->name) : QString::fromStdString(res.engine),
            run.molecule,
            info ? QString::fromStdString(osp::describe_params(*info, res.params)) : QString(),
            num(res.energy_eh, 8),
            num(res.solvation_kj, 2),
            num(gap, 3),
            num(res.dipole_debye, 3),
            res.scf_cycles ? QString::number(*res.scf_cycles) : QString(),
            QString::number(res.wall_seconds, 'f', 1),
            res.ok ? QStringLiteral("OK") : QStringLiteral("failed")};
        for (int c = 0; c < cells.size(); ++c) {
            auto* item = new QTableWidgetItem(cells[c]);
            if (c == 3 || c == 10) item->setToolTip(QString::fromStdString(res.detail));
            calcTable->setItem(r, c, item);
        }
        calcTable->selectRow(r);
    };
    auto calc_timer = new QTimer(&window);
    calc_timer->setInterval(250);
    QObject::connect(calc_timer, &QTimer::timeout, [&] {
        if (calc_probe->valid() &&
            calc_probe->wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto [ok, text] = calc_probe->get();
            calcProgStatus->setText((ok ? QStringLiteral("Ready: ") : QStringLiteral("Not available: ")) +
                                    QString::fromStdString(text));
        }
        if (calc_future->valid()) {
            if (calc_future->wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                calcRunStatus->setText(QStringLiteral("Running %1 ... %2 s")
                                           .arg(*calc_pending_label)
                                           .arg(calc_clock->elapsed() / 1000));
                return;
            }
            CalcRun run{calc_future->get(), *calc_pending_label};
            calc_runs->push_back(run);
            calc_add_row(run);
            calc_show_run(static_cast<int>(calc_runs->size()) - 1);
            report(calcRunStatus, run.result.ok
                                      ? QStringLiteral("Finished: %1").arg(QString::fromStdString(run.result.detail))
                                      : QStringLiteral("Failed: %1").arg(QString::fromStdString(run.result.detail)));
            calcRunBtn->setEnabled(true);
        }
        if (!calc_future->valid() && !calc_probe->valid()) calc_timer->stop();
    });
    QObject::connect(calcEngine, &QComboBox::currentIndexChanged, [&](int) {
        calc_build_form();
        calc_start_probe();
        calc_timer->start();
    });
    QObject::connect(calcOverride, &QCheckBox::toggled, [&](bool on) {
        calcCharge->setEnabled(on);
        calcMult->setEnabled(on);
    });
    QObject::connect(calcXyzBtn, &QPushButton::clicked, [&] {
        const QString f = QFileDialog::getOpenFileName(&window, QStringLiteral("Open XYZ"), QString(),
                                                       QStringLiteral("XYZ files (*.xyz)"));
        if (f.isEmpty()) return;
        QFile file(f);
        if (!file.open(QIODevice::ReadOnly)) {
            report(calcRunStatus, QStringLiteral("Cannot read %1").arg(f));
            return;
        }
        *calc_xyz = {QString::fromUtf8(file.readAll()).toStdString(), QFileInfo(f).completeBaseName()};
        calcGeomBox->setCurrentIndex(2);
        report(calcRunStatus, QStringLiteral("Loaded %1 - XYZ input is neutral singlet unless you set "
                                             "charge/multiplicity.").arg(QFileInfo(f).fileName()));
    });
    QObject::connect(calcProgBtn, &QPushButton::clicked, [&] {
        if (calc_engine() == "tblite") {
            const QString f = QFileDialog::getOpenFileName(&window, QStringLiteral("Locate tblite"));
            if (f.isEmpty()) return;
            calc_tblite.program = QDir::toNativeSeparators(f).toStdString();
            settings.setValue(QStringLiteral("research/tblite"), QDir::toNativeSeparators(f));
        } else {
            bool ok = false;
            const QString v = QInputDialog::getText(
                &window, QStringLiteral("Python with PySCF"),
                QStringLiteral("Full path to a Python that has PySCF installed\n"
                               "(on Windows: wsl:<distro>:<python path inside WSL>):"),
                QLineEdit::Normal, QString::fromStdString(calc_pyscf.program), &ok);
            if (!ok || v.trimmed().isEmpty()) return;
            calc_pyscf.program = v.trimmed().toStdString();
            settings.setValue(QStringLiteral("research/pyscf_python"), v.trimmed());
        }
        calc_start_probe();
        calc_timer->start();
    });
    QObject::connect(calcPresetBox, &QComboBox::activated, [&](int index) {
        if (index <= 0) return;
        const QString key = calcPresetBox->itemData(index).toString();
        if (key.startsWith(QStringLiteral("b:"))) {
            for (const auto& [name, p] : calc_builtin_presets(calc_engine()))
                if (name == key.mid(2)) calc_write_params(p);
        } else {
            const QString json =
                settings.value(QStringLiteral("research/presets/") + QString::fromStdString(calc_engine()) +
                               QStringLiteral("/") + key.mid(2))
                    .toString();
            std::string err;
            if (auto p = osp::params_from_json(json.toStdString(), err)) calc_write_params(*p);
        }
        report(calcRunStatus, QStringLiteral("Loaded preset %1").arg(calcPresetBox->itemText(index)));
    });
    QObject::connect(calcPresetSave, &QPushButton::clicked, [&] {
        bool ok = false;
        const QString name = QInputDialog::getText(&window, QStringLiteral("Save preset"),
                                                   QStringLiteral("Name for these settings:"),
                                                   QLineEdit::Normal, QString(), &ok)
                                 .trimmed()
                                 .replace(QLatin1Char('/'), QLatin1Char('-'));
        if (!ok || name.isEmpty()) return;
        settings.setValue(QStringLiteral("research/presets/") + QString::fromStdString(calc_engine()) +
                              QStringLiteral("/") + name,
                          QString::fromStdString(osp::params_to_json(calc_read_params())));
        calc_fill_presets();
        report(calcRunStatus, QStringLiteral("Saved preset %1").arg(name));
    });
    QObject::connect(calcPresetDel, &QPushButton::clicked, [&] {
        const QString key = calcPresetBox->currentData().toString();
        if (!key.startsWith(QStringLiteral("u:"))) {
            report(calcRunStatus, QStringLiteral("Choose one of your own presets to delete."));
            return;
        }
        settings.remove(QStringLiteral("research/presets/") + QString::fromStdString(calc_engine()) +
                        QStringLiteral("/") + key.mid(2));
        calc_fill_presets();
    });
    QObject::connect(calcReset, &QPushButton::clicked, [&] { calc_write_params({}); });
    QObject::connect(calcRunBtn, &QPushButton::clicked, [&] {
        const std::string engine = calc_engine();
        const auto* info = osp::research_engine_info(engine);
        const osp::ParamSet params = calc_read_params();
        if (const auto issues = osp::validate_params(*info, params); !issues.empty()) {
            report(calcRunStatus, QStringLiteral("Fix the settings: %1").arg(QString::fromStdString(issues.front())));
            return;
        }
        osp::ResearchInput in;
        QString label;
        if (calcGeomBox->currentIndex() == 2) {
            if (calc_xyz->first.empty()) {
                report(calcRunStatus, QStringLiteral("Load an XYZ file first."));
                return;
            }
            in.xyz = calc_xyz->first;
            in.label = calc_xyz->second.toStdString();
            label = calc_xyz->second;
        } else {
            const int mi = calcMolBox->currentIndex();
            if (mi < 0 || mi >= static_cast<int>(wb.entries().size())) {
                report(calcRunStatus, QStringLiteral("Choose a molecule."));
                return;
            }
            const osp::Molecule& m = wb.entries()[static_cast<std::size_t>(mi)].molecule;
            std::string opt_xyz;
            QString geom = QStringLiteral("force field");
            if (calcGeomBox->currentIndex() == 0) {
                const auto it = xtb_results.find(m.id);
                if (it != xtb_results.end() && it->second.signature == signature(m) &&
                    it->second.result.ok) {
                    opt_xyz = it->second.result.xyz;
                    geom = QStringLiteral("xtb");
                }
            }
            std::string err;
            const auto made = osp::research_input_from_molecule(m, opt_xyz, err);
            if (!made) {
                report(calcRunStatus, QStringLiteral("Cannot use %1: %2")
                                          .arg(QString::fromStdString(m.id), QString::fromStdString(err)));
                return;
            }
            in = *made;
            label = QStringLiteral("%1 (%2 geometry)").arg(QString::fromStdString(m.id), geom);
        }
        if (calcOverride->isChecked()) {
            in.charge = calcCharge->value();
            in.multiplicity = calcMult->value();
        }
        if (const auto issues = osp::validate_research_input(in); !issues.empty()) {
            report(calcRunStatus, QStringLiteral("Input problem: %1").arg(QString::fromStdString(issues.front())));
            return;
        }
        settings.setValue(QStringLiteral("research/last/") + QString::fromStdString(engine),
                          QString::fromStdString(osp::params_to_json(params)));
        const osp::ResearchRunOptions opts = calc_opts();
        *calc_pending_label = label;
        calc_clock->start();
        calcRunBtn->setEnabled(false);
        *calc_future = std::async(std::launch::async, [in, params, opts, engine] {
            return engine == "pyscf" ? osp::run_pyscf(in, params, opts) : osp::run_tblite(in, params, opts);
        });
        calc_timer->start();
    });
    QObject::connect(calcTable, &QTableWidget::currentCellChanged,
                     [&](int row, int, int, int) { calc_show_run(row); });
    QObject::connect(calcCopyBtn, &QPushButton::clicked, [&] {
        QGuiApplication::clipboard()->setText(calcDetail->toPlainText());
    });
    QObject::connect(calcCopyParamsBtn, &QPushButton::clicked, [&] {
        const int row = calcTable->currentRow();
        if (row < 0 || row >= static_cast<int>(calc_runs->size())) return;
        QGuiApplication::clipboard()->setText(QString::fromStdString(
            osp::params_to_json((*calc_runs)[static_cast<std::size_t>(row)].result.params)));
        statusBar->showMessage(QStringLiteral("Settings copied as JSON."), 5000);
    });
    QObject::connect(calcUseGeomBtn, &QPushButton::clicked, [&] {
        const int row = calcTable->currentRow();
        if (row < 0 || row >= static_cast<int>(calc_runs->size())) return;
        const auto& run = (*calc_runs)[static_cast<std::size_t>(row)];
        if (run.result.optimised_xyz.empty()) return;
        *calc_xyz = {run.result.optimised_xyz, QStringLiteral("run %1 geometry").arg(row + 1)};
        calcGeomBox->setCurrentIndex(2);
        report(calcRunStatus, QStringLiteral("Next run uses the optimised geometry of run %1.").arg(row + 1));
    });
    QObject::connect(calcCsvBtn, &QPushButton::clicked, [&] {
        if (calc_runs->empty()) return;
        const QString f = QFileDialog::getSaveFileName(&window, QStringLiteral("Export runs"),
                                                       QStringLiteral("osp-calculations.csv"),
                                                       QStringLiteral("CSV (*.csv)"));
        if (f.isEmpty()) return;
        QFile file(f);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            report(calcRunStatus, QStringLiteral("Cannot write %1").arg(f));
            return;
        }
        auto q = [](QString s) { return QLatin1Char('"') + s.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"'); };
        QString out = QStringLiteral("run,engine,version,molecule,ok,energy_eh,gas_energy_eh,solvation_kj,"
                                     "homo_ev,lumo_ev,dipole_debye,scf_cycles,wall_s,detail,settings_json\n");
        auto num = [](const std::optional<double>& v) { return v ? QString::number(*v, 'g', 12) : QString(); };
        for (std::size_t k = 0; k < calc_runs->size(); ++k) {
            const auto& r = (*calc_runs)[k].result;
            out += QStringList{QString::number(k + 1), QString::fromStdString(r.engine),
                               QString::fromStdString(r.program_version), q((*calc_runs)[k].molecule),
                               r.ok ? QStringLiteral("1") : QStringLiteral("0"), num(r.energy_eh),
                               num(r.gas_energy_eh), num(r.solvation_kj), num(r.homo_ev), num(r.lumo_ev),
                               num(r.dipole_debye), r.scf_cycles ? QString::number(*r.scf_cycles) : QString(),
                               QString::number(r.wall_seconds, 'f', 2), q(QString::fromStdString(r.detail)),
                               q(QString::fromStdString(osp::params_to_json(r.params)))}
                       .join(QLatin1Char(',')) +
                   QLatin1Char('\n');
        }
        file.write(out.toUtf8());
        report(calcRunStatus, QStringLiteral("Exported %1 run(s) to %2").arg(calc_runs->size()).arg(f));
    });
    QObject::connect(calcClearBtn, &QPushButton::clicked, [&] {
        calc_runs->clear();
        calcTable->setRowCount(0);
        calcDetail->clear();
    });
    on_workbench_changed = calc_refresh_molecules;
    calcUseGeomBtn->setEnabled(false);
    calc_build_form();
    calc_start_probe();
    calc_timer->start();

    // ---- initial state ----
    refresh_search_targets();
    wbRefresh();
    refresh_routes();

    // Size to the available screen instead of a fixed height that can
    // exceed it; every tab scales down cleanly.
    QRect avail(0, 0, 1280, 800);
    if (QScreen* screen = QGuiApplication::primaryScreen())
        avail = screen->availableGeometry();
    const int w = std::min(1400, static_cast<int>(avail.width() * 0.85));
    const int h = std::min(900, static_cast<int>(avail.height() * 0.85));
    window.resize(w, h);
    window.move(avail.x() + (avail.width() - w) / 2,
                avail.y() + (avail.height() - h) / 2);
    window.setMinimumSize(760, 520);
    window.show();
    statusBar->showMessage(QStringLiteral("Ready - synthetic demo data, offline."));
    return app.exec();
}
