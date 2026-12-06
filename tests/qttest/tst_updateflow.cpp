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
// The program updater against a server speaking GitHub's API, inside a
// running QElectroTech: check, the offer dialog, download, the checks of
// size and SHA-256, the question about modified projects, and starting
// the helper. Run by tests/updater/run_update_flow.py, which serves the
// release over HTTPS on 127.0.0.1 and checks what the helper did after
// this program ended. Without QET_UPDATE_FLOW it is skipped.
#include "qetapptest.h"

#include "qetproject.h"
#include "qetresult.h"
#include "updater/updater.h"

#include <QAbstractButton>
#include <QDialog>
#include <QFile>
#include <QMessageBox>
#include <QPushButton>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTimer>

class TestUpdateFlow : public QObject
{
	Q_OBJECT
	private:
		QStringList m_messages;	///< every message box shown
		QString m_save_answer;	///< button of the save question

		/// answer what the updater and QElectroTech ask
		void answerDialogs(const QString &offer_button)
		{
			auto *timer = new QTimer(this);
			timer->setInterval(50);
			connect(timer, &QTimer::timeout, this, [this, offer_button]() {
				QWidget *w = QApplication::activeModalWidget();
				if (!w) return;
				if (auto *box = qobject_cast<QMessageBox *>(w)) {
					m_messages << box->text();
						// QElectroTech: save the modified project?
					for (QAbstractButton *b : box->buttons())
						if (!m_save_answer.isEmpty() && box->standardButton(b) != QMessageBox::NoButton
						    && b->text().remove(QLatin1Char('&')).contains(m_save_answer, Qt::CaseInsensitive)) {
							b->click();
							return;
						}
					box->accept();
					return;
				}
				if (auto *d = qobject_cast<QDialog *>(w); d && d->windowTitle() == QStringLiteral("Update available")) {
					for (QPushButton *b : d->findChildren<QPushButton *>())
						if (b->text() == offer_button) { b->click(); return; }
				}
			});
			timer->start();
		}

	private slots:
	void initTestCase()
	{
		if (qEnvironmentVariable("QET_UPDATE_FLOW").isEmpty())
			QSKIP("run by tests/updater/run_update_flow.py");
		if (!Updater::available())
			QSKIP("this build has no update source (QET_UPDATE_REPOSITORY)");
			// the test server's certificate
		QSslConfiguration c = QSslConfiguration::defaultConfiguration();
		c.addCaCertificates(QSslCertificate::fromPath(qEnvironmentVariable("QET_UPDATE_FLOW_CA")));
		QSslConfiguration::setDefaultConfiguration(c);
		QFile out(qEnvironmentVariable("QET_UPDATE_FLOW_OUT") + QStringLiteral("/workdir.txt"));
		QVERIFY(out.open(QIODevice::WriteOnly));
		out.write(Updater::workDir().toUtf8());
			// the result of an earlier run is not this run's
		QFile::remove(Updater::workDir() + QStringLiteral("/last-result.json"));
	}

	void flow()
	{
		const QString scenario = qEnvironmentVariable("QET_UPDATE_FLOW");
		QSignalSpy checked(&Updater::instance(), &Updater::checked);

		if (scenario == QLatin1String("check")) {
				// at start (quiet): the release is read and offered;
				// "Later" leaves everything as it is
			answerDialogs(QStringLiteral("Later"));
			Updater::instance().check(nullptr, true);
			QTRY_COMPARE_WITH_TIMEOUT(checked.size(), 1, 20000);
			const UpdateRelease r = checked.at(0).at(0).value<UpdateRelease>();
			QVERIFY2(checked.at(0).at(1).toString().isEmpty(), qPrintable(checked.at(0).at(1).toString()));
			QVERIFY(r.valid);
			QVERIFY(r.isNewerThan(Updater::build()));
			QVERIFY(r.package());
			QCOMPARE(r.notes, QStringLiteral("* a change"));
			QTRY_VERIFY_WITH_TIMEOUT(!QApplication::activeModalWidget(), 5000);
			QVERIFY(QSettings().value(QStringLiteral("updates/skipped_build")).isNull());
			return;
		}
		if (scenario == QLatin1String("other-repository")) {
			answerDialogs(QString());
			Updater::instance().check(nullptr, false);
			QTRY_COMPARE_WITH_TIMEOUT(checked.size(), 1, 20000);
			QVERIFY(checked.at(0).at(1).toString().contains(QStringLiteral("this build updates from")));
			QTRY_VERIFY_WITH_TIMEOUT(!m_messages.isEmpty(), 5000);
			return;
		}
		if (scenario == QLatin1String("skip")) {
				// "Skip this build": not offered again at start
			answerDialogs(QStringLiteral("Skip this build"));
			Updater::instance().check(nullptr, false);
			QTRY_COMPARE_WITH_TIMEOUT(checked.size(), 1, 20000);
			QTRY_VERIFY_WITH_TIMEOUT(!QApplication::activeModalWidget(), 5000);
			QCOMPARE(QSettings().value(QStringLiteral("updates/skipped_build")).toInt(), 99999);
			return;
		}

			// install, corrupt, cancel-save: a modified project is open
		QETDiagramEditor *editor = QetAppTest::editor();
		QVERIFY(editor);
		editor->newProject();
		QetAppTest::diagram()->project()->setFilePath(qEnvironmentVariable("QET_UPDATE_FLOW_OUT")
							      + QStringLiteral("/open.qet"));
		QetAppTest::diagram()->project()->write();
		if (scenario == QLatin1String("cancel-save")) {
			QetAppTest::diagram()->project()->setTitle(QStringLiteral("changed"));
			QetAppTest::diagram()->project()->setModified(true);
			m_save_answer = QStringLiteral("Cancel");
		}
		answerDialogs(QStringLiteral("Install now"));
		Updater::instance().check(nullptr, false);
		QTRY_COMPARE_WITH_TIMEOUT(checked.size(), 1, 20000);
			// the download and what follows it
		if (scenario == QLatin1String("corrupt")) {
			QTRY_VERIFY_WITH_TIMEOUT(m_messages.join('\n').contains(QStringLiteral("SHA-256")), 30000);
			QVERIFY(!QETApp::registeredProjects().isEmpty());	// nothing closed
		} else if (scenario == QLatin1String("cancel-save")) {
			QTRY_VERIFY_WITH_TIMEOUT(m_messages.join('\n').contains(QStringLiteral("projects are still open")), 30000);
			QVERIFY(!QETApp::registeredProjects().isEmpty());
		} else {
				// installed: the projects were closed, the helper
				// started, QElectroTech asked to quit
			QTRY_VERIFY_WITH_TIMEOUT(QETApp::registeredProjects().isEmpty(), 30000);
			QTest::qWait(500);
			QVERIFY2(!m_messages.join('\n').contains(QStringLiteral("not")), qPrintable(m_messages.join('\n')));
		}
		QFile done(qEnvironmentVariable("QET_UPDATE_FLOW_OUT") + QStringLiteral("/messages.txt"));
		QVERIFY(done.open(QIODevice::WriteOnly));
		done.write(m_messages.join('\n').toUtf8());
	}
};

QET_APP_TEST_MAIN(TestUpdateFlow)
#include "tst_updateflow.moc"
