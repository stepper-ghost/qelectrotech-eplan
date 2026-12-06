// SPDX-License-Identifier: GPL-2.0-or-later
// The add-on manager, offscreen and with settings of its own: add-ons on,
// the reference add-ons of misc/addons as developer folder, and a local
// repository index made from their packages. Checks the lists, and saves a
// picture of each tab and of the selected add-on (for the documentation).
// Usage: addon_manager_probe <report> <picture folder> <add-ons folder> <index file>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include "../../sources/qetapp.h"
#include "../../sources/qetproject.h"
#include "../../sources/qetmessagebox.h"
#include "../../sources/addons/addonmanagerdialog.h"
#include "../../sources/addons/addonregistry.h"

static void check(bool value, const char *why) { if (!value) throw std::runtime_error(why); }
static void waitFor(const std::function<bool()> &done, int ms)
{
	QElapsedTimer timer; timer.start();
	while (!done() && timer.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 50);
}

int main(int argc, char **argv)
{
	if (argc < 5) return 2;
	const QString report = QString::fromLocal8Bit(argv[1]);
	const QString output = QString::fromLocal8Bit(argv[2]);
	const QString addons = QString::fromLocal8Bit(argv[3]);
	const QString index = QString::fromLocal8Bit(argv[4]);
	QTemporaryDir isolated;
	QByteArray config = "--config-dir=" + isolated.path().toUtf8();
	QByteArray data = "--data-dir=" + isolated.path().toUtf8();
	QByteArray collection = "--common-elements-dir=" + isolated.path().toUtf8();
	char *args[] = {argv[0], config.data(), data.data(), collection.data()}; int count = 4;
	QApplication app(count, args);
	std::freopen(report.toLocal8Bit().constData(), "w", stdout);
	std::setbuf(stdout, nullptr);
	QSettings::setDefaultFormat(QSettings::IniFormat);
	QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, isolated.path());
	QSettings().setValue(QStringLiteral("addons/enabled"), true);
	QSettings().setValue(QStringLiteral("addons/developer_mode"), true);
	QSettings().setValue(QStringLiteral("addons/developer_folders"), QStringList{addons});
	QSettings().setValue(QStringLiteral("addons/repositories"), QStringList{index});
	QETProject::setBackupEnabled(false); QET::QetMessageBox::setNonInteractive(true);
	QDir().mkpath(output);
	try {
		auto *qet = new QETApp; Q_UNUSED(qet);
		AddonRegistry::instance().reload();
		AddonManagerDialog dialog;
		dialog.resize(1000, 640);
		dialog.show();
		QApplication::processEvents();

		auto *tabs = dialog.findChild<QTabWidget *>();
		check(tabs && tabs->count() >= 3, "three tabs");
		auto *list = tabs->widget(0)->findChild<QListWidget *>();
		check(tabs && list, "tabs and list");
		std::printf("installed: %d\n", list->count());
		QStringList names;
		for (int i = 0; i < list->count(); ++i) names << list->item(i)->text();
		std::printf("  %s\n", qPrintable(names.join(QStringLiteral(" | "))));
			// the reference add-ons of this edition (misc/addons)
		const int expected = int(QDir(addons).entryList(QDir::Dirs | QDir::NoDotAndDotDot).count());
		std::printf("expected: %d\n", expected);
		check(expected >= 1 && list->count() >= expected, "the reference add-ons are listed");

		tabs->setCurrentIndex(0);
		for (int i = 0; i < list->count(); ++i) {
			list->setCurrentRow(i);
			QApplication::processEvents();
			const QString id = list->item(i)->text().section(QLatin1Char(' '), 0, 0).toLower();
			const QString file = QStringLiteral("%1/installed-%2.png").arg(output).arg(i + 1);
			check(dialog.grab().save(file), "picture saved");
			std::printf("picture %s: %s\n", qPrintable(file), qPrintable(id));
		}

		tabs->setCurrentIndex(1);
		QApplication::processEvents();
		QPushButton *refresh = nullptr;
		for (QPushButton *b : dialog.findChildren<QPushButton *>())
			if (b->text() == QObject::tr("Check the repositories", "AddonManagerDialog")
			    || b->text() == QStringLiteral("Check the repositories")) refresh = b;
		check(refresh, "Check the repositories button");
		refresh->click();
		auto *offers = tabs->widget(1)->findChild<QTreeWidget *>();
		waitFor([&] {return offers && offers->topLevelItemCount() > 0;}, 20000);
		for (QLabel *l : tabs->widget(1)->findChildren<QLabel *>())
			std::printf("state: %s\n", qPrintable(l->text()));
		check(offers && offers->topLevelItemCount() >= expected, "the repository offers the reference add-ons");
		std::printf("offered: %d\n", offers->topLevelItemCount());
		for (int i = 0; i < offers->topLevelItemCount(); ++i) {
			const QTreeWidgetItem *it = offers->topLevelItem(i);
			std::printf("  %s %s (%s)\n", qPrintable(it->text(0)), qPrintable(it->text(1)), qPrintable(it->text(2)));
		}
		check(dialog.grab().save(output + QStringLiteral("/available.png")), "picture saved");

		tabs->setCurrentIndex(2);
		QApplication::processEvents();
		check(dialog.grab().save(output + QStringLiteral("/developer.png")), "picture saved");
		std::printf("OK\n");
	} catch (const std::exception &e) {
		std::printf("FAIL: %s\n", e.what());
		return 1;
	}
	return 0;
}
