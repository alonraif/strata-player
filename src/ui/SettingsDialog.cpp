#include "SettingsDialog.h"
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QSettings>

bool SettingsDialog::hwaccel() { return QSettings().value("settings/hwaccel", true).toBool(); }
double SettingsDialog::prerollSeconds() { return QSettings().value("settings/preroll", 60.0).toDouble(); }
double SettingsDialog::openTimeout() { return QSettings().value("settings/openTimeout", 10.0).toDouble(); }
bool SettingsDialog::smoothScaling() { return QSettings().value("settings/smooth", true).toBool(); }
int SettingsDialog::deinterlace() { return QSettings().value("settings/deinterlace", -1).toInt(); }
void SettingsDialog::setDeinterlace(int mode) { QSettings().setValue("settings/deinterlace", mode); }

SettingsDialog::SettingsDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Settings"));
    auto* f = new QFormLayout(this);
    m_hw = new QCheckBox(tr("Hardware decoding (VideoToolbox / VAAPI / D3D11VA / NVDEC)"));
    m_hw->setChecked(hwaccel());
    m_smooth = new QCheckBox(tr("Smooth (bilinear) video scaling"));
    m_smooth->setChecked(smoothScaling());
    m_preroll = new QDoubleSpinBox;
    m_preroll->setRange(0, 600); m_preroll->setSuffix(" s"); m_preroll->setValue(prerollSeconds());
    m_preroll->setToolTip(tr("Length of the recorder pre-roll ring buffer; 0 disables it. Applies to the next opened source."));
    m_timeout = new QDoubleSpinBox;
    m_timeout->setRange(1, 120); m_timeout->setSuffix(" s"); m_timeout->setValue(openTimeout());
    f->addRow(m_hw);
    f->addRow(m_smooth);
    f->addRow(tr("Recorder pre-roll"), m_preroll);
    f->addRow(tr("Open timeout"), m_timeout);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    f->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, this, [this] { save(); accept(); });
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void SettingsDialog::save() {
    QSettings s;
    s.setValue("settings/hwaccel", m_hw->isChecked());
    s.setValue("settings/smooth", m_smooth->isChecked());
    s.setValue("settings/preroll", m_preroll->value());
    s.setValue("settings/openTimeout", m_timeout->value());
    emit changed();
}
