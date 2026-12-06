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
/*
	qet-updater: started by QElectroTech after the user agreed to an
	update and QElectroTech closed its projects. It waits for QElectroTech
	to end, puts the new version in place (updateinstall.h), starts it and
	watches it for a while: if it ends with an error at once, the old
	version is put back and started. What happened is written to the
	result file QElectroTech reads at its next start.

	qet-updater --pid N --kind zip|file --package P --target T
		    [--executable REL] --result R [--build B] [--watch S]
		    [-- arguments of the restarted program]
*/
#include "updateinstall.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#	include <windows.h>
#else
#	include <csignal>
#	include <sys/wait.h>
#	include <unistd.h>
#endif

namespace {
	using namespace qet_update;

	std::string json(const std::string &s)
	{
		std::string o = "\"";
		for (const char c : s) {
			if (c == '"' || c == '\\') { o += '\\'; o += c; }
			else if (c == '\n') o += "\\n";
			else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
			else o += c;
		}
		return o + "\"";
	}

	void writeResult(const fs::path &file, bool ok, bool rolled_back, const std::string &build,
			 const std::string &message)
	{
		if (file.empty()) return;
		std::error_code ec;
		fs::create_directories(file.parent_path(), ec);
		std::ofstream f(file, std::ios::trunc);
		f << "{\"ok\": " << (ok ? "true" : "false") << ", \"rolledBack\": "
		  << (rolled_back ? "true" : "false") << ", \"build\": " << json(build)
		  << ", \"message\": " << json(message) << "}\n";
	}

		/// wait until process @p pid has ended (at most @p seconds)
	bool waitForEnd(long pid, int seconds)
	{
		if (pid <= 0) return true;
#ifdef _WIN32
		HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid));
		if (!h) return true;
		const DWORD r = WaitForSingleObject(h, DWORD(seconds) * 1000);
		CloseHandle(h);
		return r == WAIT_OBJECT_0;
#else
		for (int i = 0; i < seconds * 10; ++i) {
			if (kill(pid_t(pid), 0) != 0) return true;
				// ended, its parent has not collected it yet (Linux)
			std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
			std::string line;
			if (stat && std::getline(stat, line)) {
				const size_t close = line.rfind(')');
				if (close != std::string::npos && close + 2 < line.size() && line[close + 2] == 'Z')
					return true;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
		return false;
#endif
	}

		/**
			Start @p program with @p args and watch it for @p seconds.
			@return false when it could not start or ended with an
			error within that time
		*/
	bool startAndWatch(const fs::path &program, const std::vector<std::string> &args, int seconds,
			   std::string *why)
	{
#ifdef _WIN32
		std::wstring cmd = L"\"" + program.wstring() + L"\"";
		for (const std::string &a : args) cmd += L" \"" + fs::path(a).wstring() + L"\"";
		STARTUPINFOW si{};
		si.cb = sizeof si;
		PROCESS_INFORMATION pi{};
		std::vector<wchar_t> line(cmd.begin(), cmd.end());
		line.push_back(0);
		if (!CreateProcessW(program.wstring().c_str(), line.data(), nullptr, nullptr, FALSE,
				    DETACHED_PROCESS, nullptr, program.parent_path().wstring().c_str(), &si, &pi)) {
			*why = "cannot start " + program.string();
			return false;
		}
		CloseHandle(pi.hThread);
		bool ok = true;
		if (WaitForSingleObject(pi.hProcess, DWORD(seconds) * 1000) == WAIT_OBJECT_0) {
			DWORD code = 0;
			GetExitCodeProcess(pi.hProcess, &code);
			if (code != 0) { ok = false; *why = "the new version ended at once (exit code " + std::to_string(code) + ")"; }
		}
		CloseHandle(pi.hProcess);
		return ok;
#else
		const pid_t child = fork();
		if (child < 0) { *why = "cannot start " + program.string(); return false; }
		if (child == 0) {
			setsid();
			std::vector<std::string> all{program.string()};
			all.insert(all.end(), args.begin(), args.end());
			std::vector<char *> argv;
			for (std::string &a : all) argv.push_back(a.data());
			argv.push_back(nullptr);
			execv(program.c_str(), argv.data());
			_exit(127);
		}
		for (int i = 0; i < seconds * 10; ++i) {
			int status = 0;
			const pid_t r = waitpid(child, &status, WNOHANG);
			if (r == child) {
				if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return true;
				*why = WIFEXITED(status)
					? "the new version ended at once (exit code " + std::to_string(WEXITSTATUS(status)) + ")"
					: std::string("the new version crashed at start");
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
		return true;
#endif
	}
}

int main(int argc, char *argv[])
{
	Plan plan;
	long pid = 0;
	int watch = 15;
	std::string build;
	fs::path result;
	std::vector<std::string> restart_args;
	for (int i = 1; i < argc; ++i) {
		const std::string a = argv[i];
		auto value = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
		if (a == "--") { for (++i; i < argc; ++i) restart_args.push_back(argv[i]); break; }
		else if (a == "--pid") pid = std::stol(value());
		else if (a == "--kind") plan.kind = value();
		else if (a == "--package") plan.package = fs::u8path(value());
		else if (a == "--target") plan.target = fs::u8path(value());
		else if (a == "--executable") plan.executable = fs::u8path(value());
		else if (a == "--result") result = fs::u8path(value());
		else if (a == "--build") build = value();
		else if (a == "--watch") watch = std::stoi(value());
		else { std::fprintf(stderr, "qet-updater: unknown argument %s\n", a.c_str()); return 2; }
	}
	if (plan.kind.empty() || plan.package.empty() || plan.target.empty()) {
		std::fprintf(stderr, "qet-updater: --kind, --package and --target are needed\n");
		return 2;
	}
	if (!waitForEnd(pid, 120)) {
		writeResult(result, false, false, build, "QElectroTech did not end; nothing was changed");
		return 1;
	}
	std::string error;
	if (!install(plan, &error)) {
			// the old version is in place: start it again
		writeResult(result, false, true, build, error);
		std::string why;
		startAndWatch(program(plan), restart_args, 0, &why);
		return 1;
	}
	std::string why;
	if (!startAndWatch(program(plan), restart_args, watch, &why)) {
		std::string back;
		const bool restored = rollback(plan, &back);
		writeResult(result, false, restored, build, restored ? why : why + "; " + back);
		if (restored) startAndWatch(program(plan), restart_args, 0, &back);
		return 1;
	}
	writeResult(result, true, false, build, "installed");
	return 0;
}
