// PrintClubEmu2 - command line runner (headless; used for testing)
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Imaha486
#include "../stv/stv.h"
#include "../stv/romset.h"
#include "../version.h"
#include "../util/fileio.h"
#include "../util/png.h"
#include "../pc2/pc2board.h"
#include "../pc2/sj1.h"
#include "../pc2/sheet.h"
#include "../pc2/camera_look.h"
#include <map>
#include <cstdio>
#include <chrono>
#include <memory>
#include "../util/winperf.h"
#include <cstdlib>
#include <cstring>
#include <string>

using namespace pc2;

// binary PPM (P6) picture as 0x00RRGGBB
static bool readPpm(const std::string& path, std::vector<uint32_t>& px, int& w, int& h)
{
    FILE* f = pc2::openUtf8(path.c_str(), "rb");
    if (!f) return false;
    int mx = 0; bool ok = false;
    if (std::fscanf(f, "P6 %d %d %d", &w, &h, &mx) == 3 && w > 0 && h > 0) {
        std::fgetc(f);
        std::vector<uint8_t> raw((size_t)w * h * 3);
        if (std::fread(raw.data(), 1, raw.size(), f) == raw.size()) {
            px.resize((size_t)w * h);
            for (size_t i = 0; i < px.size(); i++) px[i] = (uint32_t)raw[i * 3] << 16 | raw[i * 3 + 1] << 8 | raw[i * 3 + 2];
            ok = true;
        }
    }
    std::fclose(f);
    return ok;
}

static void usage()
{
    std::printf(
        "PrintClubEmu2 command-line v" PC2_VERSION_TEXT "\n"
        "pc2emu_cli --romdir <folder|set.zip> [--game <set name>] [--bios <file>] [--list]\n"
        "           [--eeprom <file>] [--frames N] [--trace <file>] [--trace-frames N]\n"
        "           [--dump-wramh <file>] [--log-unmapped] [--snap <frame>:<file.png>]...\n"
        "           [--key <frame>:<test|service|coin|start|b1..b4|up|down|left|right>[:<frames>]]...\n"
        "           [--film <image>] [--film-dummy] [--film-ppm <pic.ppm>]... [--film-export <dir>] [--film-eject <frame>] [--sheet 1|2|2w|4|16] [--sheet-fit packed|crop|whole|stretch] [--sheet-aspect <percent>] [--sheet-guides] [--camera-ccd] [--camera-soft] [--print-dir <dir>] [--loopback] [--log-remote] [--wav <file.wav>] [--async-render] [--camera <picture.ppm>]\n");
}

#ifdef _WIN32
#include <shellapi.h>
// argv in UTF-8 (the narrow argv uses the ANSI code page and loses Japanese names)
static char** utf8Args(int& argc)
{
    static std::vector<std::string> store;
    static std::vector<char*> ptrs;
    LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!w) return nullptr;
    for (int i = 0; i < argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(n > 0 ? n - 1 : 0, '\0');
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w[i], -1, &s[0], n, nullptr, nullptr);
        store.push_back(s);
    }
    LocalFree(w);
    for (auto& s : store) ptrs.push_back(&s[0]);
    ptrs.push_back(nullptr);
    return ptrs.data();
}
#endif

int main(int argc, char** argv)
{
#ifdef _WIN32
    if (char** u = utf8Args(argc)) argv = u;
#endif
    std::string dumpV, biosPath, romDir, game = "prc297wi", eepromPath, tracePath, dumpH, saveEeprom;
    int frames = 60, traceFrames = 0, traceStart = 0;
    std::vector<std::string> filmSj1;
    int filmEject = -1;
    std::vector<std::string> filmPpm;
    std::string filmExport;
    bool listOnly = false;
    bool logUnmapped = false, filmDummy = false, loopback = false, logRemote = false;
    std::string filmPath, printDir, wavPath;
    SheetLayout sheet; bool sheetOn = false;
    CameraTune camTune; bool camTuneOn = false;
    bool asyncRender = false;
    std::string cameraPath;
    std::map<int, std::string> snaps;   // frame -> png path
    struct Press { int frame, len; int port; uint8_t mask; };
    std::vector<Press> presses;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--bios") biosPath = next();
        else if (a == "--romdir") romDir = next();
        else if (a == "--game") game = next();
        else if (a == "--eeprom") eepromPath = next();
        else if (a == "--list") listOnly = true;
        else if (a == "--save-eeprom") saveEeprom = next();
        else if (a == "--frames") frames = std::atoi(next().c_str());
        else if (a == "--trace") tracePath = next();
        else if (a == "--trace-frames") traceFrames = std::atoi(next().c_str());
        else if (a == "--trace-start") traceStart = std::atoi(next().c_str());
        else if (a == "--dump-wramh") dumpH = next();
        else if (a == "--dump-vdp2") dumpV = next();
        else if (a == "--log-unmapped") logUnmapped = true;
        else if (a == "--film") filmPath = next();
        else if (a == "--film-dummy") filmDummy = true;
        else if (a == "--film-sj1") filmSj1.push_back(next());
        else if (a == "--film-ppm") filmPpm.push_back(next());
        else if (a == "--film-export") filmExport = next();
        else if (a == "--film-eject") filmEject = std::atoi(next().c_str());
        else if (a == "--print-dir") printDir = next();
        else if (a == "--sheet") { std::string v = next(); sheet.applySplit(std::atoi(v.c_str()), !v.empty() && v.back() == 'w'); sheetOn = true; }
        else if (a == "--sheet-fit") { std::string v = next(); sheet.fit = v == "crop" ? SheetLayout::Crop : v == "whole" ? SheetLayout::Whole : v == "stretch" ? SheetLayout::Stretch : SheetLayout::Packed; }
        else if (a == "--sheet-aspect") sheet.aspectPercent = std::atoi(next().c_str());
        else if (a == "--sheet-guides") sheet.guides = true;
        else if (a == "--camera-ccd") { camTune.ccd = true; camTuneOn = true; }
        else if (a == "--camera-soft") { camTune.softW = 320; camTune.softH = 240; camTuneOn = true; }
        else if (a == "--wav") wavPath = next();
        else if (a == "--async-render") asyncRender = true;
        else if (a == "--camera") cameraPath = next();
        else if (a == "--loopback") loopback = true;
        else if (a == "--log-remote") logRemote = true;
        else if (a == "--key") {              // --key <frame>:<test|service|coin|start>[:<frames>]
            std::string v = next();
            int fr = std::atoi(v.c_str());
            size_t c1 = v.find(':'); std::string rest = c1 == std::string::npos ? "" : v.substr(c1 + 1);
            size_t c2 = rest.find(':'); std::string nm = rest.substr(0, c2);
            int len = c2 == std::string::npos ? 6 : std::atoi(rest.substr(c2 + 1).c_str());
            int port = 2; uint8_t m = 0;
            if (nm == "coin") m = 0x01; else if (nm == "test") m = 0x04; else if (nm == "service") m = 0x08; else if (nm == "start") m = 0x10;
            else { port = 0;                 // IOGA PORT-A (player 1)
                   if (nm == "b1") m = 0x01; else if (nm == "b2") m = 0x02; else if (nm == "b3") m = 0x04; else if (nm == "b4") m = 0x08;
                   else if (nm == "down") m = 0x10; else if (nm == "up") m = 0x20; else if (nm == "right") m = 0x40; else if (nm == "left") m = 0x80; }
            if (m) presses.push_back({ fr, len, port, m });
        }
        else if (a == "--snap") {             // --snap <frame>:<file.png>
            std::string v = next(); size_t c = v.find(':');
            if (c != std::string::npos) snaps[std::atoi(v.substr(0, c).c_str())] = v.substr(c + 1);
        }
        else { usage(); return 1; }
    }
    if (romDir.empty()) { usage(); return 1; }

    RomLibrary lib;
    lib.setRoot(romDir, biosPath);
    if (listOnly) {
        for (int i = 0; i < kGameCount; i++) {
            const GameInfo& gi = kGameList[i];
            std::vector<std::string> miss;
            bool ok = lib.complete(gi, &miss);
            std::printf("%-10s %-9s %s%s\n", gi.id, ok ? (gi.supported ? "OK" : "PROTECTED") : "missing", gi.title,
                        ok ? "" : ("  [" + std::to_string(miss.size()) + " files]").c_str());
        }
        return 0;
    }
    static Stv stv;
    const GameInfo* g = findGameInfo(game.c_str());
    if (!g) { std::fprintf(stderr, "unknown game %s\n", game.c_str()); return 1; }
    LoadReport rep;
    if (!lib.load(*g, stv, rep)) { std::fprintf(stderr, "%s: %s\n", g->id, rep.error.c_str()); return 1; }
    std::fprintf(stderr, "%s: %s\nBIOS: %s (%s)\n", g->id, g->title, rep.bios ? rep.bios->label : "unknown", rep.biosPath.c_str());
    for (const auto& w : rep.warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
    // EEPROM: use the given file if it exists; otherwise start from the built-in
    // 1-player settings (and write them to that file at exit, if a path was given).
    if (eepromPath.empty() || !stv.eeprom.load(eepromPath)) {
        bool factory = !rep.nv.empty() && stv.eeprom.loadImage(rep.nv.data(), rep.nv.size());
        if (!factory) stv.eeprom.loadStvDefault1P();
        std::fprintf(stderr, "EEPROM: %s%s\n", factory ? "factory image of the set" : "built-in 1P settings",
                     eepromPath.empty() ? "" : " (file not found, will be created)");
        if (!eepromPath.empty()) stv.eeprom.dirty = true;
    }

    if (logUnmapped)
        stv.onUnmapped = [&](const char* w, uint32_t a, uint32_t v) {
            std::fprintf(stderr, "[f%llu] unmapped %s %08X = %X (PC %08X)\n",
                (unsigned long long)stv.frameCount, w, a, v, stv.master.PC);
        };

    FILE* tf = nullptr;
    static const bool traceAll = getenv("PC2_TRACEREGS") != nullptr;   // also R4-R7 (not MAME-comparable)
    auto hook = [&tf](Sh2& c, uint32_t pc, uint16_t op) {
        (void)op;
        if (traceAll) std::fprintf(tf, "%08X %08X %08X %08X %08X %08X %08X %08X %08X %08X\n", c.R[0], c.R[1], c.R[2], c.R[3], c.R[4], c.R[5], c.R[6], c.R[7], c.R[15], pc);
        else std::fprintf(tf, "%08X %08X %08X %08X %08X %08X\n", c.R[0], c.R[1], c.R[2], c.R[3], c.R[15], pc);
    };
    static char tbuf[1 << 20];

    // Print Club 2 cabinet peripherals
    static Pc2Board board(stv);
    board.uartLoopback = loopback;
    if (!filmPath.empty() && board.film.loadImage(filmPath))
        std::fprintf(stderr, "film: %s\n", filmPath.c_str());
    else if (!filmPpm.empty()) {             // card with photos made from PPM pictures (SJ1 encoder test)
        std::vector<SmartMedia::File> files;
        for (size_t i = 0; i < filmPpm.size(); i++) {
            std::vector<uint32_t> px; int w = 0, h = 0;
            if (!readPpm(filmPpm[i], px, w, h)) { std::fprintf(stderr, "cannot read %s\n", filmPpm[i].c_str()); continue; }
            std::vector<uint32_t> fit; fitPicture(px.data(), w, h, fit);
            char n[32]; std::snprintf(n, sizeof n, "SEGA_%03d.SJ1", (int)files.size() + 1);
            files.push_back({ n, makeSj1(fit.data()) });
        }
        board.film.format(files);
        board.film.dirty = !filmPath.empty();
        std::fprintf(stderr, "film: %d photo(s)\n", (int)files.size());
    }
    else if (!filmSj1.empty()) {             // debug: card with the given SJ1 files as SEGA_001.SJ1 ...
        std::vector<SmartMedia::File> files;
        for (size_t i = 0; i < filmSj1.size(); i++) {
            FILE* f = pc2::openUtf8(filmSj1[i].c_str(), "rb");
            if (!f) continue;
            std::vector<uint8_t> d; int c;
            while ((c = std::fgetc(f)) != EOF) d.push_back((uint8_t)c);
            std::fclose(f);
            char n[32]; std::snprintf(n, sizeof n, "SEGA_%03d.SJ1", (int)i + 1);
            files.push_back({ n, d });
        }
        board.film.format(files);
        board.film.dirty = !filmPath.empty();
        std::fprintf(stderr, "film: %d SJ1 file(s)\n", (int)files.size());
    }
    else if (filmDummy) {
        // placeholder photo file: only the SJPX header is valid (image format not decoded yet)
        std::vector<uint8_t> sj(16384, 0);
        const char hdr[6] = { 'S', 'J', 'P', 'X', 1, 0 };
        for (int i = 0; i < 6; i++) sj[i] = (uint8_t)hdr[i];
        sj[0x30] = 0x01; sj[0x31] = 0x40; sj[0x32] = 0x00; sj[0x33] = 0xF0;   // 320 x 240
        sj[0x3A] = 0x02; sj[0x3E] = 0x10;                                     // offset 0x200, size 0x1000
        board.film.format({ { "SEGA_001.SJ1", sj } });
        board.film.dirty = !filmPath.empty();   // --film <new file> --film-dummy: save the formatted card
        std::fprintf(stderr, "film: dummy (1 placeholder photo)\n");
    }
    if (!cameraPath.empty()) {                       // camera picture from a binary PPM (P6) file
        std::vector<uint32_t> px; int w = 0, h = 0;
        if (readPpm(cameraPath, px, w, h)) {
            if (camTuneOn) {                           // the same adjustment the Windows version applies
                CameraProcessor cp; std::vector<uint32_t> o; int ow = 0, oh = 0;
                cp.process(px.data(), w, h, camTune, o, ow, oh);
                px.swap(o); w = ow; h = oh;
            }
            board.setCameraFrame(px.data(), w, h);
            std::fprintf(stderr, "camera: %s (%dx%d)\n", cameraPath.c_str(), w, h);
        }
    }
    if (!filmExport.empty() && board.film.present) {  // write the files of the film (and the JPEG inside each SJ1)
        std::vector<SmartMedia::File> files;
        if (board.film.readFiles(files))
            for (const auto& fl : files) {
                std::string p = filmExport + "/" + fl.name83;
                if (FILE* o = pc2::openUtf8(p.c_str(), "wb")) { std::fwrite(fl.data.data(), 1, fl.data.size(), o); std::fclose(o); }
                std::vector<uint8_t> j = sj1Jpeg(fl.data);
                if (!j.empty()) {
                    std::string pj = p.substr(0, p.size() - 4) + ".jpg";
                    if (FILE* o = pc2::openUtf8(pj.c_str(), "wb")) { std::fwrite(j.data(), 1, j.size(), o); std::fclose(o); }
                }
                std::fprintf(stderr, "export: %s (%zu bytes)\n", fl.name83.c_str(), fl.data.size());
            }
        else std::fprintf(stderr, "export: cannot read the film\n");
    }
    int memIn = 0, printed = 0;
    board.onRemoteCommand = [&](int cmd, int dev) {
        if (logRemote) std::fprintf(stderr, "[f%llu] printer remote: cmd %02X dev %02X\n", (unsigned long long)stv.frameCount, cmd, dev);
    };
    std::vector<uint32_t> captured;
    int capW = 0, capH = 0;
    board.onMemoryIn = [&]() {
        board.printImage(captured, capW, capH);    // the printer receives the frame memory picture
        memIn++;
        if (!printDir.empty()) writePng(printDir + "/memory_in_" + std::to_string(memIn) + ".png", captured.data(), capW, capH, capW);
    };
    board.onPrint = [&]() {
        printed++;
        std::fprintf(stderr, "[f%llu] PRINT (%d)\n", (unsigned long long)stv.frameCount, printed);
        if (!printDir.empty() && capW) writePng(printDir + "/print_" + std::to_string(printed) + ".png", captured.data(), capW, capH, capW);
        if (!printDir.empty() && capW && sheetOn) {        // the sticker sheet at 300 dpi
            std::vector<uint32_t> sh; int sw = 0, shh = 0;
            renderSheet(captured.data(), capW, capH, sheet, 300 / 25.4, sh, sw, shh);
            writePng(printDir + "/sheet_" + std::to_string(printed) + ".png", sh.data(), sw, shh, sw);
        }
    };

    stv.reset();
    board.reset();
    std::vector<int16_t> wav;
    std::unique_ptr<Vdp2Async> async;
    if (asyncRender) { async = std::make_unique<Vdp2Async>(); stv.vdp2Async = async.get(); }
#ifdef _WIN32
    if (int n = preferPerformanceCores()) std::fprintf(stderr, "running on performance cores (%d CPU sets)\n", n);
#endif
    auto benchStart = std::chrono::steady_clock::now();
    stv.profClock = []() -> uint64_t { return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    for (int f = 0; f < frames; f++) {
        stv.inputs.port[2] = 0xFF;            // IOGA PORT-C, active low
        stv.inputs.port[0] = 0xFF;            // IOGA PORT-A
        for (const auto& p : presses)
            if (f >= p.frame && f < p.frame + p.len) stv.inputs.port[p.port] &= (uint8_t)~p.mask;
        if (!tracePath.empty() && f == traceStart) {
            tf = pc2::openUtf8(tracePath.c_str(), "w");
            if (tf) { std::setvbuf(tf, tbuf, _IOFBF, sizeof tbuf); stv.master.traceHook = hook; }
        }
        if (tf && traceFrames && f == traceStart + traceFrames) { stv.master.traceHook = nullptr; std::fclose(tf); tf = nullptr; }
        if (const char* bp = getenv("PC2_BRK")) {           // debug: "start:addr,addr,..." print regs when the master reaches addr
            static int bs = -1; static std::vector<uint32_t> ba;
            if (bs < 0) {
                bs = std::atoi(bp);
                const char* q = std::strchr(bp, ':');
                while (q && *q) { q++; ba.push_back((uint32_t)std::strtoul(q, nullptr, 16)); q = std::strchr(q, ','); }
            }
            if (f == bs) {
                static Stv* sp = &stv;
                stv.master.traceHook = [](Sh2& c, uint32_t pc, uint16_t) {
                    for (uint32_t a : ba) if (a == pc)
                        std::fprintf(stderr, "[brk f%llu] %08X r0=%08X r4=%08X r5=%08X r6=%08X r7=%08X pr=%08X r15=%08X\n",
                            (unsigned long long)sp->frameCount, pc, c.R[0], c.R[4], c.R[5], c.R[6], c.R[7], c.PR, c.R[15]);
                };
            }
        }
        if (const char* hp = getenv("PC2_PCHIST")) {        // debug: PC histogram of both CPUs, "start:frames:file"
            static int hs = -1, hn = 0; static std::string hf;
            static std::map<uint32_t, uint64_t> hist[2];
            if (hs < 0) { char buf[256]; std::sscanf(hp, "%d:%d:%255s", &hs, &hn, buf); hf = buf; }
            if (f == hs) {
                stv.master.traceHook = [](Sh2&, uint32_t pc, uint16_t) { hist[0][pc]++; };
                stv.slave.traceHook = [](Sh2&, uint32_t pc, uint16_t) { hist[1][pc]++; };
            }
            if (f == hs + hn) {
                stv.master.traceHook = nullptr; stv.slave.traceHook = nullptr;
                if (FILE* o = pc2::openUtf8(hf.c_str(), "w")) {
                    for (int c = 0; c < 2; c++) for (auto& kv : hist[c]) std::fprintf(o, "%d %08X %llu\n", c, kv.first, (unsigned long long)kv.second);
                    std::fclose(o);
                }
            }
        }
        if (f == filmEject) { board.film.present = false; std::fprintf(stderr, "[f%d] film ejected\n", f); }
        static const bool ftLog = getenv("PC2_FRAMETIME") != nullptr;
        auto ft0 = std::chrono::steady_clock::now();
        stv.runFrame();
        if (const char* sd = getenv("PC2_SNDDIFF")) {      // debug: "from:to" sound RAM bytes changed per frame
            static int a0 = -1, a1 = 0; static std::vector<uint8_t> prev;
            if (a0 < 0) std::sscanf(sd, "%d:%d", &a0, &a1);
            if (f >= a0 && f <= a1) {
                if (!prev.empty()) {
                    int n = 0, lo = -1, hi = -1;
                    for (size_t i = 0; i < prev.size(); i++) if (prev[i] != stv.soundRam[i]) { n++; if (lo < 0) lo = (int)i; hi = (int)i; }
                    std::fprintf(stderr, "[snd] f%d changed %d (%05X-%05X)\n", f, n, lo, hi);
                }
                prev = stv.soundRam;
            }
        }
        if (ftLog) {
            double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ft0).count();
            if (ms > (getenv("PC2_FRAMETIME")[0] == 'a' ? 0.0 : 12.0)) std::fprintf(stderr, "[ft] f%d %.1f ms\n", f, ms);
        }
        if (!wavPath.empty()) { wav.insert(wav.end(), stv.scsp.out.begin(), stv.scsp.out.end()); }
        stv.scsp.out.clear();
        auto it = snaps.find(f + 1);
        if (it != snaps.end())
            writePng(it->second, stv.displayFrame().data(), stv.displayWidth(), stv.displayHeight(), stv.displayWidth());
    }
    if (tf) std::fclose(tf);
    if (!wavPath.empty()) {
        if (FILE* wf = pc2::openUtf8(wavPath.c_str(), "wb")) {
            auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, wf); };
            auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, wf); };
            uint32_t bytes = (uint32_t)(wav.size() * 2);
            std::fwrite("RIFF", 1, 4, wf); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, wf);
            u32(16); u16(1); u16(2); u32(44100); u32(44100 * 4); u16(4); u16(16);
            std::fwrite("data", 1, 4, wf); u32(bytes); std::fwrite(wav.data(), 2, wav.size(), wf);
            std::fclose(wf);
        }
    }
    if (!filmPath.empty() && board.film.present && board.film.dirty) board.film.saveImage(filmPath);
    if (!saveEeprom.empty()) stv.eeprom.save(saveEeprom);
    if (!eepromPath.empty() && stv.eeprom.dirty) stv.eeprom.save(eepromPath);
    if (!dumpV.empty()) {
        FILE* f = pc2::openUtf8(dumpV.c_str(), "wb");
        if (f) { std::fwrite(stv.vdp2Vram.data(), 1, stv.vdp2Vram.size(), f); std::fclose(f); }
    }
    if (const char* ps = getenv("PC2_DUMPSNDRAM")) {
        if (FILE* f = pc2::openUtf8(ps, "wb")) { std::fwrite(stv.soundRam.data(), 1, stv.soundRam.size(), f); std::fclose(f); }
    }
    if (const char* pl = getenv("PC2_DUMPWRAML")) {
        if (FILE* f = pc2::openUtf8(pl, "wb")) { std::fwrite(stv.wramL.data(), 1, stv.wramL.size(), f); std::fclose(f); }
    }
    if (const char* pf = getenv("PC2_DUMPFMEM")) {
        if (FILE* f = pc2::openUtf8(pf, "wb")) { std::fwrite(board.fmem.data(), 1, board.fmem.size(), f); std::fclose(f); }
    }
    if (const char* p1 = getenv("PC2_DUMPVDP1")) {   // debug: VDP1 VRAM + both frame buffers
        FILE* f = pc2::openUtf8(p1, "wb");
        if (f) { std::fwrite(stv.vdp1Vram.data(), 1, stv.vdp1Vram.size(), f);
                 for (int y = 0; y < 256; y++) for (int x = 0; x < 512; x++) { uint16_t v = stv.vdp1.displayPixel(x, y); std::fputc(v >> 8, f); std::fputc(v & 255, f); }
                 std::fwrite(stv.vdp2Cram.data(), 1, stv.vdp2Cram.size(), f);
                 std::fclose(f); }
    }
    if (!dumpH.empty()) {
        FILE* f = pc2::openUtf8(dumpH.c_str(), "wb");
        if (f) { std::fwrite(stv.wramH.data(), 1, stv.wramH.size(), f); std::fclose(f); }
    }
    if (const char* p2 = getenv("PC2_DUMPVDP2")) {   // debug: VDP2 VRAM
        if (FILE* f = pc2::openUtf8(p2, "wb")) { std::fwrite(stv.vdp2Vram.data(), 1, stv.vdp2Vram.size(), f); std::fclose(f); }
    }
    if (getenv("PC2_VDP2REGS")) {
        for (int i = 0; i < 0x120; i += 2) std::printf("%03X:%02X%02X%s", i, stv.vdp2Regs[i], stv.vdp2Regs[i + 1], (i % 32 == 30) ? "\n" : " ");
    }
    std::printf("%s\n%s\n", stv.master.debugState().c_str(), stv.slave.debugState().c_str());
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - benchStart).count();
    std::printf("time %.2f s (%.1f fps, %.2f ms/frame: CPU %.2f / VDP2 %.2f / VDP1 %.2f / sound %.2f)\n", secs, frames / secs, secs * 1000.0 / frames,
                stv.prof[0] / 1e6 / frames, stv.prof[1] / 1e6 / frames, stv.prof[2] / 1e6 / frames, stv.prof[3] / 1e6 / frames);
    std::printf("instructions/frame: master %.0f slave %.0f, idle-skipped cycles/frame: master %.0f slave %.0f\n",
                (double)stv.master.instructions / frames, (double)stv.slave.instructions / frames,
                (double)stv.master.idleSkipped / frames, (double)stv.slave.idleSkipped / frames);
    std::printf("ran %d frames, master PC=%08X slave PC=%08X (slave %s)\n", frames, stv.master.PC, stv.slave.PC,
                stv.slave.halted() ? "halted" : "running");
    return 0;
}
