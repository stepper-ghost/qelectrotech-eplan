/*
	Copyright 2006-2026 The QElectroTech Team
	This file is part of QElectroTech.

	QElectroTech is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 2 of the License, or
	(at your option) any later version.

	QElectroTech is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with QElectroTech.  If not, see <http://www.gnu.org/licenses/>.
*/
// File > Import EPLAN project (.zw1, .epdz): the notice before the import
// (ImportConsent) and the box that writes the parts into the company
// collection, off by default as upstream (--ohne-sammlung), with its note
// about third-party symbols. The translation itself (tools/eplan_import) has
// its own tests.

#include "import/eplanproject/eplanprojectimportdialog.h"
#include "import/importconsent.h"
#include "qetapptest.h"

#include <QCheckBox>
#include <QLabel>

class TestEplanProjectImport : public QObject
{
	Q_OBJECT

	private slots:
		void partsOnlyInTheProjectByDefault()
		{
			const QStringList plain = EplanProjectImportDialog::arguments(
						QStringLiteral("s.py"), QStringLiteral("p.epdz"), QStringLiteral("t.qet"),
						false, false, false);
			QVERIFY(!plain.contains(QStringLiteral("--collection")));
			QVERIFY(!plain.contains(QStringLiteral("--ohne-sammlung")));
			QVERIFY(EplanProjectImportDialog::arguments(
					QStringLiteral("s.py"), QStringLiteral("p.epdz"), QStringLiteral("t.qet"),
					false, false, true).contains(QStringLiteral("--collection")));

				// the box is off unless it was ticked last time, the note below it
			QSettings().remove(QStringLiteral("eplanimport/project_collection"));
			EplanProjectImportDialog dialog(QetAppTest::editor());
			QCheckBox *keep = nullptr;
			for (QCheckBox *b : dialog.findChildren<QCheckBox *>())
				if (b->text().contains(QStringLiteral("company collection"))) keep = b;
			QVERIFY(keep);
			QVERIFY(!keep->isChecked());
			bool note = false;
			for (QLabel *l : dialog.findChildren<QLabel *>())
				note = note || l->text().contains(QStringLiteral("publish"));
			QVERIFY(note);
		}

		void consentText()
		{
				// the notice File > Import EPLAN project shows before the import
				// (the dialog itself is tested with the sPlan and WSCAD imports)
			using C = ImportConsent;
			QVERIFY(C::title(C::Source::EplanProject).contains(QStringLiteral(".epdz")));
			QVERIFY(C::title(C::Source::EplanProject).contains(QStringLiteral(".zw1")));
			const QString text = C::text(C::Source::EplanProject);
			QVERIFY(text.contains(QStringLiteral("EPLAN project")));
			QVERIFY(text.contains(QStringLiteral("right to use")));
			QVERIFY(text.contains(QStringLiteral("publish or redistribute")));
			QVERIFY(text != C::text(C::Source::Wscad));
		}

		void menuHasTheCommand()
		{
			QETDiagramEditor *e = QetAppTest::editor();
			QVERIFY(e);
			QVERIFY(e->findChild<QAction *>(QStringLiteral("import_eplan_project")));
		}
};

int main(int argc, char **argv)
{
	return QetAppTest::run<TestEplanProjectImport>(argc, argv);
}
#include "tst_eplanprojectimport.moc"
