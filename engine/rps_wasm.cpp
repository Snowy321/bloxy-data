/*
  Hushhush RPS V6, an analysis engine derived from Fairy-Stockfish.
  Copyright (C) 2026 Wilson Wang

  Modified from Fairy-Stockfish (https://github.com/fairy-stockfish/Fairy-Stockfish)
  in September 2026: a 9x9 "rps-v6" variant, a WebAssembly port, and the
  analysis layer in js/. See SOURCE.md.

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.

  The neural network file rps-v6.nnue is NOT covered by this licence:
  it is trained data, loaded at run time, Copyright (C) 2026 Wilson Wang,
  all rights reserved.
*/

/*
  WebAssembly entry point for the RPS V6 engine.

  The native engine blocks on std::cin inside UCI::loop, which a browser cannot
  do on the thread that has to keep answering events. The module therefore keeps
  the loop untouched and swaps the streams underneath it:

    * std::cin  reads from a queue that postMessage() fills, so the engine
      thread parks in getline() until a command arrives;
    * std::cout and std::cerr split output into lines and hand each one to the
      JavaScript main thread, which forwards it verbatim.

  UCI::loop, the search and the thread pool are used exactly as they are
  natively, so "stop" still lands on a search in progress: the loop thread is
  free while the pool works, which is what makes infinite analysis usable.

  Nothing here is engine-specific beyond the include list; all RPS behaviour
  lives in the engine itself, reached over plain UCI.
*/

#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <mutex>
#include <streambuf>
#include <string>
#include <thread>

#include <emscripten.h>
#include <emscripten/bind.h>
#include <emscripten/threading.h>

#include "bitboard.h"
#include "endgame.h"
#include "evaluate.h"
#include "misc.h"
#include "piece.h"
#include "position.h"
#include "psqt.h"
#include "search.h"
#include "thread.h"
#include "tt.h"
#include "tune.h"
#include "uci.h"
#include "variant.h"
#include "xboard.h"

using namespace Stockfish;

namespace {

// Commands arrive on the JavaScript thread and are consumed by the engine
// thread, which sleeps in underflow() whenever the queue runs dry.
class CommandBuffer : public std::streambuf {
public:
    void push(const std::string& command) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            queue.push_back(command);
        }
        ready.notify_one();
    }

protected:
    int_type underflow() override {
        std::unique_lock<std::mutex> lock(mutex);
        ready.wait(lock, [this] { return !queue.empty(); });
        current = std::move(queue.front());
        queue.pop_front();
        lock.unlock();

        current.push_back('\n');
        setg(&current[0], &current[0], &current[0] + current.size());
        return traits_type::to_int_type(current[0]);
    }

private:
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::string> queue;
    std::string current;
};

// Engine output is line-oriented, and every consumer of it is too, so lines are
// reassembled here rather than in JavaScript. Search threads write through
// sync_cout, which already serialises whole lines; the mutex only guards the
// partial line held between calls.
class OutputBuffer : public std::streambuf {
protected:
    int_type overflow(int_type ch) override {
        if (ch != traits_type::eof())
        {
            char c = char(ch);
            append(&c, 1);
        }
        return ch;
    }

    std::streamsize xsputn(const char* text, std::streamsize count) override {
        append(text, count);
        return count;
    }

private:
    void append(const char* text, std::streamsize count) {
        std::lock_guard<std::mutex> lock(mutex);
        for (std::streamsize i = 0; i < count; ++i)
            if (text[i] == '\n')
                emit();
            else
                pending.push_back(text[i]);
    }

    // Called with the mutex held. The copy is released by the JavaScript side
    // once it has been read, because the proxied call runs later, on the main
    // thread, and must not depend on this thread's buffer still existing.
    void emit() {
        char* line = strdup(pending.c_str());
        pending.clear();
        if (!line)
            return;

        MAIN_THREAD_ASYNC_EM_ASM({
            var text = UTF8ToString($0);
            _free($0);
            if (Module.onEngineLine)
                Module.onEngineLine(text);
        }, line);
    }

    std::mutex mutex;
    std::string pending;
};

CommandBuffer commands;
OutputBuffer output;
bool started = false;

void engine_main() {
    char program[] = "rps-engine";
    char* argv[] = { program, nullptr };

    pieceMap.init();
    variants.init();
    CommandLine::init(1, argv);
    UCI::init(Options);
    Tune::init();
    PSQT::init(variants.find(Options["UCI_Variant"])->second);
    Bitboards::init();
    Position::init();
    Bitbases::init();
    Endgames::init();
    Threads.set(size_t(Options["Threads"]));
    Search::clear();
    Eval::NNUE::init();

    std::cout << engine_info() << std::endl;

    UCI::loop(1, argv);

    Threads.set(0);
    variants.clear_all();
    pieceMap.clear_all();
    delete XBoard::stateMachine;

    std::cout << "info string engine stopped" << std::endl;
}

} // namespace

// Boots the engine on its own thread. Everything the engine does that can block
// — initialisation, getline(), waiting for the search to finish — happens
// there, so the thread that owns the module's event loop never stalls.
void start() {
    if (started)
        return;
    started = true;

    std::cout.rdbuf(&output);
    std::cerr.rdbuf(&output);
    std::cin.rdbuf(&commands);

    std::thread(engine_main).detach();
}

// Queues one UCI command. Safe to call before start() and while a search runs;
// "stop" and "quit" are read by the loop thread as soon as the search returns
// control to it, which is immediately, because the search runs in the pool.
void command(std::string line) {
    commands.push(line);
}

EMSCRIPTEN_BINDINGS(rps_engine) {
    emscripten::function("start", &start);
    emscripten::function("command", &command);
}
