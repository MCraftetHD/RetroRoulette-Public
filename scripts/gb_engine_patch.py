#!/usr/bin/env python3
"""The changes Retro Roulette makes to its pinned gbcllr engine checkout.

Why a patch rather than a pin bump
----------------------------------
``third_party/gbcllr`` is a submodule at a fixed commit, so a fresh clone has
the upstream source and nothing else. Two things the launcher needs are not in
it.

**1. Cheats.** The engine compiles SameBoy with ``GB_DISABLE_CHEATS
GB_DISABLE_CHEAT_SEARCH`` and never lists ``cheats.c`` in ``core_sources``, so
there is no cheat register and no Game Genie decoder in the binary. Every Game
Boy invincibility code -- which is "hold address X at value Y" -- has nowhere to
go. SameBoy's own implementation gets the hard part right and is still in the
tree; it is switched on here, and given the three things the host needs: register
a code, switch the whole set on or off, and re-read a file while the game runs so
a reward can be granted, expire, and be granted again without a restart.

**2. Keyboard *and* pad.** ``desktop.cpp`` gates every pad read on
``source >= 2`` and every key read on ``source == 1``, so a session is either a
keyboard or a controller, never both. Writing ``source 2`` for a player with a
pad would take their keyboard away; leaving the default ``1`` makes a controller
do nothing at all, which is the bug this fixes. A fourth value, ``source 3``,
means both.

ROM codes work through the recompiled path too, which is worth stating because it
is the first thing that looks like a problem. ``tools/recompile.py`` emits
``static void llr_op_XX(GB_gameboy_t *gb) { op_XX(gb, 0xXX); }`` -- it calls
SameBoy's own opcode handlers, which read through ``GB_read_memory``, which calls
``GB_apply_cheat``. The generated *bodies* bypass it, but the opcode fetch does
not, and a fetch is all a code that rewrites an instruction needs.

That was measured rather than assumed, and the measurement is why this file has
two fixes in ``cheats.c`` and not one. ``GB_apply_cheat`` returns early while
``!boot_rom_finished``, so an address is only ever patched once the boot logo has
been dismissed; a code at an address the boot ROM itself executes never fires.
And a six-character code has no old value, so registering it with
``use_old_value=true`` compared a byte that was really the end of a zeroed
buffer: retargeting the boot jump with a six-character code left the run's digest
identical, and the same edit as a nine-character code changed it.

One limit remains, and it is SameBoy's rather than this patch's: a six-character
code can only target a byte whose value the code's author knew to be zero, since
the absent old value decodes as zero. A six-character code against a non-zero
byte is inert on hardware too, so nothing is lost -- the nine-character form is
what carries a compare byte, and that is the form Game Boy code lists use.

Shape
-----
The same shape as ``scripts/build_snes.py``'s ``patch_framework_*``: text
substitutions against exact anchors, each of which must match exactly once, so an
engine update that moves something fails loudly rather than applying half a
patch. Nothing is written unless every anchor in the whole patch matched.
Applying is idempotent: the first edit carries a marker and ``is_applied()``
looks for it.
"""

from __future__ import annotations

import pathlib

#: Bumped when a change here should retire every existing GB build. Folded into
#: the engine tree's name by ``scripts/build_gb.py``, so a changed patch means a
#: changed tree -- which matters because an appended cheat was measured against
#: a binary in which cheats did not exist.
PATCH_REVISION = "gb-engine-hooks-v3"


def _console_effects_digest() -> str:
    """Digest of the embedded effect runtime's contents.

    The patch copies scripts/runner_effects_console.c into the engine tree. A
    revision string cannot see an edit to that file, so a tree patched before
    the edit kept being reused and a fix to the filters never reached a Game Boy
    build. Folding the contents in makes the identity honest.
    """
    import hashlib

    runtime = pathlib.Path(__file__).resolve().parent / "runner_effects_console.c"
    try:
        return hashlib.sha256(runtime.read_bytes()).hexdigest()[:16]
    except OSError:
        return "no-console-effects-runtime"


#: The revision as build_gb.py should use it: the string above plus the runtime.
EFFECTIVE_PATCH_REVISION = f"{PATCH_REVISION}-{_console_effects_digest()}"

#: In the engine source only after the patch has been applied.
_MARKER = "Retro Roulette: gb engine hooks"


class EnginePatchError(RuntimeError):
    """An anchor did not match: the checked-out engine is not the pinned one."""


def _replace_once(source: str, old: str, new: str, where: str) -> str:
    count = source.count(old)
    if count != 1:
        raise EnginePatchError(
            f"{where}: expected exactly one match for the anchor, found {count}. "
            "The pinned gbcllr revision has moved; update scripts/gb_engine_patch.py."
        )
    return source.replace(old, new, 1)


# ── The edits ────────────────────────────────────────────────────────────────
# Each returns the new text for one file. They are all computed before anything
# is written, so a failure part-way through leaves the checkout untouched.

def _cmake(source: str) -> str:
    """Cheats on, and cheats.c actually compiled.

    ``cheats.c`` was never in the source list, so enabling the feature alone would
    have left SameBoy's declarations without their definitions. The search half
    stays disabled: the engine has no use for a RAM search, and turning it off is
    what keeps that half of the same file out.
    """
    source = _replace_once(
        source,
        "  GB_DISABLE_CHEATS GB_DISABLE_CHEAT_SEARCH GB_DISABLE_REWIND GB_DISABLE_TIMEKEEPING",
        "  GB_DISABLE_CHEAT_SEARCH GB_DISABLE_REWIND GB_DISABLE_TIMEKEEPING",
        "CMakeLists.txt: enable cheat support",
    )
    source = _replace_once(
        source,
        "set(core_sources ${gbcllr_audio_source} native_wait camera ${gbcllr_display_source}",
        "set(core_sources ${gbcllr_audio_source} native_wait camera cheats ${gbcllr_display_source}",
        "CMakeLists.txt: compile cheats.c",
    )
    source = _replace_once(
        source,
        "option(GBCLLR_NETPLAY \"Build the experimental recomp-net connected host\" OFF)",
        "option(GBCLLR_NETPLAY \"Build the experimental recomp-net connected host\" OFF)\n"
        "# Retro Roulette: gb engine hooks -- the live cheat list the host rewrites.\n"
        "set(GBCLLR_CHEATS \"\" CACHE FILEPATH \"Optional host cheat list, re-read when it changes\")",
        "CMakeLists.txt: cheat list path",
    )
    return source


def _cheats_header(source: str) -> str:
    """One declaration for the host's re-read entry point.

    SameBoy's own ``GB_load_cheats`` reads its file format, which is not the
    format the host writes. This is a single function that takes the text
    directly, so the host's file format lives in one place -- gbcllr -- rather
    than being duplicated in C and in Python.
    """
    return _replace_once(
        source,
        "int GB_load_cheats(GB_gameboy_t *gb, const char *path, bool replace_existing);",
        "int GB_load_cheats(GB_gameboy_t *gb, const char *path, bool replace_existing);\n"
        "/* Retro Roulette: gb engine hooks. Register Game Genie / GameShark codes from\n"
        " * text that is already in memory. With enable_all, the whole set is switched\n"
        " * on and the cheat register becomes active; the codes themselves are added to\n"
        " * whatever this call imported. Returns the number of codes it understood. */\n"
        "int GB_set_host_cheats(GB_gameboy_t *gb, const char *text, bool enable_all);",
        "cheats.h: host entry point",
    )


def _cheats_source(source: str) -> str:
    """The host entry point, at the end of the file.

    It reads one code per line, ``#`` comments allowed, which is deliberately the
    same shape as gbcllr's ``--commands`` files so the host needs no second
    format. ``GB_import_cheat`` does the decoding (Game Genie and GameShark) and
    returns NULL for anything it does not understand; those are skipped rather
    than treated as fatal, and the return value says how many were accepted so the
    caller can tell "no codes" from "codes that made no sense".
    """
    return _replace_once(
        source,
        "int GB_load_cheats(GB_gameboy_t *gb, const char *path, bool replace_existing)",
        f"""/* {_MARKER}. Register codes from text already in memory. */
int GB_set_host_cheats(GB_gameboy_t *gb, const char *text, bool enable_all)
{{
    GB_ASSERT_NOT_RUNNING_OTHER_THREAD(gb)

    GB_remove_all_cheats(gb);
    int accepted = 0;
    char line[128];
    while (text && *text) {{
        const char *end = strchr(text, '\\n');
        size_t length = end ? (size_t)(end - text) : strlen(text);
        if (length >= sizeof(line)) length = sizeof(line) - 1;
        memcpy(line, text, length);
        line[length] = 0;
        text = end ? end + 1 : text + length;

        /* Trim, and treat a '#', or an empty line, as a comment. */
        char *code = line;
        while (*code == ' ' || *code == '\\t' || *code == '\\r') code++;
        char *tail = code + strlen(code);
        while (tail > code && (tail[-1] == ' ' || tail[-1] == '\\t' || tail[-1] == '\\r' ||
                               tail[-1] == '\\n')) *--tail = 0;
        if (*code == 0 || *code == '#') continue;

        if (GB_import_cheat(gb, code, code, true)) accepted++;
    }}

    /* The register is what makes every one of them take effect, and it starts
     * off. Switching it on here means a host that has codes never has to know
     * this exists, and a host that has none leaves it alone. */
    GB_set_cheats_enabled(gb, enable_all);
    return accepted;
}}

int GB_load_cheats(GB_gameboy_t *gb, const char *path, bool replace_existing)""",
        "cheats.c: host entry point",
    )


def _cheats_ram(source: str) -> str:
    """Let a Game Genie code name RAM, not only ROM.

    SameBoy refuses any decoded address above 0x7FFF because its target is a
    cartridge patcher. Game Boy invincibility codes are the other kind: they hold
    a *work RAM* byte -- the player's i-frame counter, health, or the "just took a
    hit" flag -- at a fixed value, which is why they are three codes and not one.
    Every write and read of work RAM goes through GB_read_memory, so the hook
    already fires there.
    """
    source = _replace_once(
        source,
        """            address = (uint16_t)(address >> 4) | (uint16_t)(address << 12);
            address ^= 0xF000;
            if (address > 0x7FFF) {
                return false;
            }
            old_value = (uint8_t)(old_value >> 2) | (uint8_t)(old_value << 6);""",
        """            address = (uint16_t)(address >> 4) | (uint16_t)(address << 12);
            address ^= 0xF000;
            /* Retro Roulette: gb engine hooks: RAM as well as ROM. */
            old_value = (uint8_t)(old_value >> 2) | (uint8_t)(old_value << 6);""",
        "cheats.c: allow a RAM address (with compare byte)",
    )
    source = _replace_once(
        source,
        """            address = (uint16_t)(address >> 4) | (uint16_t)(address << 12);
            address ^= 0xF000;
            if (address > 0x7FFF) {
                return false;
            }
            return GB_add_cheat(gb, description, address, GB_CHEAT_ANY_BANK, value, false, true, enabled);""",
        """            address = (uint16_t)(address >> 4) | (uint16_t)(address << 12);
            address ^= 0xF000;
            /* Retro Roulette: gb engine hooks: RAM as well as ROM. */
            return GB_add_cheat(gb, description, address, GB_CHEAT_ANY_BANK, value, false, true, enabled);""",
        "cheats.c: allow a RAM address",
    )
    source = _replace_once(
        source,
        """            return GB_add_cheat(gb, description, address, GB_CHEAT_ANY_BANK, value, false, true, enabled);""",
        """            /* Retro Roulette: gb engine hooks: a six-character code has no
             * old value, so it must not compare one. Upstream passed
             * use_old_value=true against a zero that is really the end of the
             * buffer, which silently disabled every six-character code. */
            return GB_add_cheat(gb, description, address, GB_CHEAT_ANY_BANK, value, 0, false, enabled);""",
        "cheats.c: a six-character code does not compare a byte",
    )
    return source


def _machine_header(source: str) -> str:
    """The machine's own pair of entry points, next to the other host hooks."""
    return _replace_once(
        source,
        "    void register_runtime_hook(std::string id,uint16_t pc,RuntimeHook,void* user=nullptr);",
        "    void register_runtime_hook(std::string id,uint16_t pc,RuntimeHook,void* user=nullptr);\n"
        "    // Retro Roulette: gb engine hooks. Owner-thread, paused. The codes are\n"
        "    // Game Genie or GameShark text, one per line; enable_all also switches the\n"
        "    // cheat register on. Returns how many codes were understood.\n"
        "    int host_cheats(std::string_view codes,bool enable_all);\n"
        "    // Re-read a code list only when the file changed. Cheap enough to call\n"
        "    // once per frame, which is what lets a reward expire by itself.\n"
        "    void host_cheat_file(const std::string& path);",
        "machine.hpp: host cheat entry points",
    )


def _machine_source(source: str) -> str:
    """The implementations, after the class's existing runtime-hook code.

    The file stamp lives on ``Impl``, not on ``Machine``: it is host bookkeeping,
    never guest state, and ``Machine`` is the object every snapshot serialises.
    """
    source = _replace_once(
        source,
        "void Machine::register_runtime_hook(std::string id,uint16_t pc,RuntimeHook callback,void* user) {",
        """/* Retro Roulette: gb engine hooks. */
int Machine::host_cheats(std::string_view codes,bool enable_all) {
    std::string text(codes);
    return GB_set_host_cheats(&impl_->gb,text.c_str(),enable_all);
}

void Machine::host_cheat_file(const std::string& path) {
    if(path.empty())return;
    std::error_code error;
    auto stamp=std::filesystem::last_write_time(path,error);
    if(error){if(impl_->cheat_file_seen_){impl_->cheat_file_seen_=false;impl_->cheat_file_size_=0;GB_set_host_cheats(&impl_->gb,"",false);}return;}
    auto size=std::filesystem::file_size(path,error);
    if(error)return;
    if(impl_->cheat_file_seen_&&impl_->cheat_file_stamp_==stamp&&impl_->cheat_file_size_==size)return;
    std::ifstream input(path,std::ios::binary);
    if(!input){return;}
    std::string text((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
    /* An empty file means "no cheats", which must switch the register off rather
     * than leave the previous set running. */
    GB_set_host_cheats(&impl_->gb,text.c_str(),!text.empty());
    impl_->cheat_file_seen_=true;
    impl_->cheat_file_stamp_=stamp;
    impl_->cheat_file_size_=size;
}

void Machine::register_runtime_hook(std::string id,uint16_t pc,RuntimeHook callback,void* user) {""",
        "machine.cpp: host cheat entry points",
    )
    return source


def _desktop_config(source: str) -> str:
    """`source 3` is keyboard *and* pad, and it is the default.

    The default changes because the alternative is the reported bug: with
    ``source 1`` a connected controller does nothing, and the player is told
    nothing. Both is what a desktop player expects, and it costs nothing when
    only one of them is present.
    """
    source = _replace_once(
        source,
        "int scale=4,fullscreen=0,volume=100,source=1,deadzone=15,state_slot=1;",
        "int scale=4,fullscreen=0,volume=100,source=3,deadzone=15,state_slot=1;",
        "desktop_ui.hpp: default input source",
    )
    return source


def _desktop_config_load(source: str) -> str:
    """Accept the new value from an existing profile, and keep 0/1/2 as they are."""
    return _replace_once(
        source,
        "            else if(key==\"source\")source=std::clamp(n,0,2);",
        "            else if(key==\"source\")source=std::clamp(n,0,3); /* 3 = keyboard and pad */",
        "desktop_ui.cpp: accept source 3",
    )


def _desktop_input(source: str) -> str:
    """Read both, for source 3.

    The two gates become ``reads_keyboard`` / ``reads_pad``, true for the old
    exclusive values exactly as before and both true for 3. Nothing else in the
    loop changes, so 0/1/2 keep their old meaning byte for byte.
    """
    source = _replace_once(
        source,
        "        uint8_t buttons=0,partner_buttons=0,virtual_buttons=0,partner_virtual=0;constexpr unsigned bits[]={2,3,1,0,4,5,7,6};\n"
        "        for(unsigned i=0;i<8;++i)if((c.source==1&&pressed(c.keys[i]))||\n"
        "            (c.source>=2&&pad_binding(pad.get(),c.pads[i],c.deadzone)))buttons|=1<<bits[i];\n"
        "        if(cooperative)for(unsigned i=0;i<8;++i)if((c.partner_source==1&&pressed(c.partner_keys[i]))||\n"
        "            (c.partner_source>=2&&pad_binding(partner_pad.get(),c.partner_pads[i],c.partner_deadzone)))partner_buttons|=1<<bits[i];\n"
        "        for(unsigned i=0;i<2;++i)if((c.source==1&&pressed(c.keys[i+8]))||\n"
        "            (c.source>=2&&pad_binding(pad.get(),c.pads[i+8],c.deadzone)))virtual_buttons|=1<<i;\n"
        "        if(cooperative)for(unsigned i=0;i<2;++i)if((c.partner_source==1&&pressed(c.partner_keys[i+8]))||\n"
        "            (c.partner_source>=2&&pad_binding(partner_pad.get(),c.partner_pads[i+8],c.partner_deadzone)))partner_virtual|=1<<i;",
        """        uint8_t buttons=0,partner_buttons=0,virtual_buttons=0,partner_virtual=0;constexpr unsigned bits[]={2,3,1,0,4,5,7,6};
        /* Retro Roulette: gb engine hooks. 1 keyboard, 2 pad, 3 both. */
        const bool reads_keys=c.source==1||c.source==3;
        const bool reads_pad=c.source>=2;
        const bool partner_reads_keys=c.partner_source==1||c.partner_source==3;
        const bool partner_reads_pad=c.partner_source>=2;
        for(unsigned i=0;i<8;++i)if((reads_keys&&pressed(c.keys[i]))||
            (reads_pad&&pad_binding(pad.get(),c.pads[i],c.deadzone)))buttons|=1<<bits[i];
        if(cooperative)for(unsigned i=0;i<8;++i)if((partner_reads_keys&&pressed(c.partner_keys[i]))||
            (partner_reads_pad&&pad_binding(partner_pad.get(),c.partner_pads[i],c.partner_deadzone)))partner_buttons|=1<<bits[i];
        for(unsigned i=0;i<2;++i)if((reads_keys&&pressed(c.keys[i+8]))||
            (reads_pad&&pad_binding(pad.get(),c.pads[i+8],c.deadzone)))virtual_buttons|=1<<i;
        if(cooperative)for(unsigned i=0;i<2;++i)if((partner_reads_keys&&pressed(c.partner_keys[i+8]))||
            (partner_reads_pad&&pad_binding(partner_pad.get(),c.partner_pads[i+8],c.partner_deadzone)))partner_virtual|=1<<i;""",
        "desktop.cpp: read keyboard and pad together",
    )
    return source


def _desktop_effects_title(source: str) -> str:
    """One window name for OBS to capture, shared with the other two consoles.

    ``title`` is the string the window is created with, so wrapping it at the
    call site covers it. Unset leaves gbcllr's own per-cartridge name alone.
    """
    return _replace_once(
        source,
        "    auto window=std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)>(SDL_CreateWindow(title.c_str(),",
        "    /* Retro Roulette: gb engine hooks. One window name for OBS to capture. */\n"
        "    {\n"
        "        char rr_title_buf[160];\n"
        "        title=rr_window_title(title.c_str(),rr_title_buf,sizeof(rr_title_buf));\n"
        "    }\n"
        "    auto window=std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)>(SDL_CreateWindow(title.c_str(),",
        "desktop.cpp: window title for capture",
    )


def _desktop_loop(source: str) -> str:
    """Poll the cheat list once per frame, before input is sampled.

    Here rather than in the frame loop proper because this is where the windowed
    host's per-frame state lives and it is already inside the try/catch the rest
    of the session uses.
    """
    return _replace_once(
        source,
        "        local_buttons=paused?0:buttons;\n        local_virtual=paused?0:virtual_buttons;",
        "        /* Retro Roulette: gb engine hooks. An edited list takes effect on the\n"
        "         * next frame, so a reward can be granted and expire without a restart. */\n"
        "        if(!c.cheats.empty())solo->host_cheat_file(c.cheats);\n"
        "        local_buttons=paused?0:buttons;\n"
        "        local_virtual=paused?0:virtual_buttons;",
        "desktop.cpp: poll the cheat list",
    )


def _desktop_locate_config(source: str) -> str:
    """The `cheats` member the loop above reads, and the option that fills it."""
    return _replace_once(
        source,
        "struct DesktopConfig {\n",
        "struct DesktopConfig {\n"
        "    // Retro Roulette: gb engine hooks. Live cheat list, re-read when it changes.\n"
        "    std::string cheats;\n",
        "desktop_ui.hpp: cheat list member",
    )


def _main_option(source: str) -> str:
    """`--cheats FILE` for the host, and `--cheat CODE` for a one-off QA run."""
    source = _replace_once(
        source,
        "        std::filesystem::path rom,frame,trace,save,boot,commands,profile,mod_package;",
        "        std::filesystem::path rom,frame,trace,save,boot,commands,profile,mod_package,cheats;",
        "main.cpp: --cheats path",
    )
    source = _replace_once(
        source,
        "            else if(a==\"--profile\")profile=value();",
        "            else if(a==\"--profile\")profile=value();\n"
        "            else if(a==\"--cheats\")cheats=value();",
        "main.cpp: --cheats value",
    )
    source = _replace_once(
        source,
        "                  \"  [--commands FILE] (offline cheat/teleport/state QA; commands run before frames/window)\\n\";",
        "                  \"  [--commands FILE] (offline cheat/teleport/state QA; commands run before frames/window)\\n\"\n"
        "                  \"  [--cheats FILE] (Game Genie / GameShark codes, one per line; --cheats with no\\n\"\n"
        "                  \"   argument is not needed: an empty file means no cheats)\\n\";",
        "main.cpp: --help",
    )
    source = _replace_once(
        source,
        "        if(window)opts.mods.clear();",
        "        if(window)opts.mods.clear();\n"
        "        /* Retro Roulette: gb engine hooks. The windowed host re-reads this file\n"
        "         * itself; the headless path below applies it once. */\n"
        "        if(window)desktop_config.cheats=cheats.string();",
        "main.cpp: hand the list to the desktop host",
    )
    return source


def _main_headless(source: str) -> str:
    """Headless runs (`--frames`) apply the list once, before the first frame."""
    return _replace_once(
        source,
        "        gbcllr::Machine m(image,opts);",
        "        gbcllr::Machine m(image,opts);\n"
        "        /* Retro Roulette: gb engine hooks. Before the first frame, so a QA run\n"
        "         * and a play session see the same codes from the same moment. */\n"
        "        if(!cheats.empty()) {\n"
        "            std::ifstream input(cheats);\n"
        "            std::string text((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());\n"
        "            const int accepted=m.host_cheats(text,!text.empty());\n"
        "            if(!accepted&&!text.empty())std::cerr<<\"gbcllr: no usable cheat code in \"<<cheats<<'\\n';\n"
        "        }",
        "main.cpp: headless cheats",
    )


def _desktop_boot(source: str) -> str:
    """Apply the profile's own cheat list before the first frame of a windowed run."""
    return _replace_once(
        source,
        "int desktop(gbcllr::Machine&, const std::filesystem::path&, bool,DesktopConfig&);",
        "int desktop(gbcllr::Machine&, const std::filesystem::path&, bool,DesktopConfig&);",
        "main.cpp: desktop declaration",
    )


def _machine_impl_members(source: str) -> str:
    """Where the file stamp lives: next to the machine, not on it.

    A `Machine` member would have to be excluded from every snapshot by hand.
    These are host bookkeeping and belong with the other host-only fields, which
    is why they are declared here rather than on the public class.
    """
    return _replace_once(
        source,
        "struct Machine::Impl {",
        """struct Machine::Impl {
    /* Retro Roulette: gb engine hooks. When `host_cheat_file` last saw the list
     * change; never guest state, so never in a snapshot. */
    bool cheat_file_seen_=false;
    std::filesystem::file_time_type cheat_file_stamp_{};
    uintmax_t cheat_file_size_=0;""",
        "machine.cpp: cheat file stamp",
    )


#: Every edit, as (relative path, transform). Order is the order of the file.
def _desktop_effects_include(source: str) -> str:
    """Include the shared viewer-effects runtime, and the copy buffer it needs.

    The runtime is scripts/runner_effects_console.c -- the same file the SNES and
    Genesis helpers embed -- so one implementation serves all three consoles and
    the launcher hashes it into each build. It is copied into src/ next to this
    file and included textually, which keeps its state static and needs no CMake
    change.

    ``presented.pixels`` is a const span over the presentation transform's own
    buffer, so the effect pass gets a copy to write into. It is kept between
    frames and resized only when the window changes shape.
    """
    return _replace_once(
        source,
        '#include "recomp_runtime_ui.h"\n',
        '#include "recomp_runtime_ui.h"\n'
        '/* Retro Roulette: gb engine hooks. Viewer effects, shared with the SNES\n'
        ' * and Genesis runners. */\n'
        'static long rr_fx_frame_counter;\n'
        '/* The runtime cannot pick its own clock -- it is included after this\n'
        ' * file has taken <time.h> -- so the host supplies its own. */\n'
        '#define RR_FX_NOW_MS() ((long long)SDL_GetTicks())\n'
        '#include "rr_viewer_effects.c"\n'
        'static std::vector<uint32_t> rr_fx_stage;\n',
        "desktop.cpp: include the viewer effects runtime",
    )


def _desktop_effects_present(source: str) -> str:
    """Run the pixel effects on the frame about to be uploaded.

    Anchored on the first ``presented`` assignment, which feeds both upload
    paths in this loop (the direct one and the native-LCD fallback), so one hook
    covers the whole present. The transform's buffer is const, hence the copy.
    """
    return _replace_once(
        source,
        "        auto presented=presentation_transform.apply(view,settings,unsigned(dest.w),unsigned(dest.h));\n",
        "        auto presented=presentation_transform.apply(view,settings,unsigned(dest.w),unsigned(dest.h));\n"
        "        /* Retro Roulette: gb engine hooks. Presentation-only: the copy is what\n"
        "         * is uploaded, so the machine's own frame and every hash stay intact. */\n"
        "        if(!native_lcd && rr_fx_wanted(rr_fx_frame_counter)) {\n"
        "            const size_t rr_fx_n=size_t(presented.width)*size_t(presented.height);\n"
        "            if(rr_fx_stage.size()!=rr_fx_n)rr_fx_stage.resize(rr_fx_n);\n"
        "            if(rr_fx_stage.data()!=presented.pixels.data()) {\n"
        "                std::memcpy(rr_fx_stage.data(),presented.pixels.data(),rr_fx_n*sizeof(uint32_t));\n"
        "                rr_fx_frame(rr_fx_stage.data(),presented.width,presented.width,presented.height,rr_fx_frame_counter);\n"
        "                presented.pixels=std::span<const uint32_t>(rr_fx_stage.data(),rr_fx_n);\n"
        "            }\n"
        "        }\n"
        "        ++rr_fx_frame_counter;\n",
        "desktop.cpp: viewer effects on the presented frame",
    )


def _desktop_effects_input(source: str) -> str:
    """Controller chaos on the GB pad word.

    The word is ``buttons``, built just above from keyboard and pad together, so
    transforming it there covers both sources. GB bit order, from the ``bits[]``
    table in this loop: 0 right, 1 left, 2 up, 3 down, 4 A, 5 B, 6 Select,
    7 Start. Swap exchanges A/B and Select/Start.
    """
    return _replace_once(
        source,
        "        local_buttons=paused?0:buttons;\n",
        "        /* Retro Roulette: gb engine hooks. Controller chaos, on the word both\n"
        "         * the keyboard and the gamepad contributed to. */\n"
        "        if(!paused)buttons=uint8_t(rr_fx_shift(buttons,rr_fx_frame_counter,\n"
        "            0x04u,0x08u,0x02u,0x01u,0x10u,0x20u,0x40u,0x80u));\n"
        "        local_buttons=paused?0:buttons;\n",
        "desktop.cpp: controller chaos",
    )


EDITS = (
    ("CMakeLists.txt", _cmake),
    ("third_party/sameboy/Core/cheats.h", _cheats_header),
    ("third_party/sameboy/Core/cheats.c", _cheats_source),
    ("third_party/sameboy/Core/cheats.c", _cheats_ram),
    ("include/gbcllr/machine.hpp", _machine_header),
    ("src/machine.cpp", _machine_impl_members),
    ("src/machine.cpp", _machine_source),
    ("src/desktop_ui.hpp", _desktop_locate_config),
    ("src/desktop_ui.hpp", _desktop_config),
    ("src/desktop_ui.cpp", _desktop_config_load),
    ("src/desktop.cpp", _desktop_input),
    ("src/desktop.cpp", _desktop_effects_include),
    ("src/desktop.cpp", _desktop_effects_present),
    ("src/desktop.cpp", _desktop_effects_input),
    ("src/desktop.cpp", _desktop_effects_title),
    ("src/desktop.cpp", _desktop_loop),
    ("src/main.cpp", _main_option),
    ("src/main.cpp", _main_headless),
)


def apply(engine: pathlib.Path) -> list[str]:
    """Patch `engine` in place; return the files written (empty if already done).

    Every source is transformed in memory first: a mismatch leaves the checkout
    exactly as it was, because a half-applied engine would compile into something
    that is neither the pinned revision nor this patch.
    """
    if is_applied(engine):
        return []

    # Several edits touch the same file, so they accumulate per path.
    pending: dict[pathlib.Path, str] = {}
    for relative, transform in EDITS:
        path = engine / relative
        original = pending.get(path)
        if original is None:
            original = path.read_text(encoding="utf-8")
        pending[path] = transform(original)

    for path, text in pending.items():
        path.write_text(text, encoding="utf-8")
    written = [str(p.relative_to(engine)) for p in pending]

    # The editor process and this patch read std::vector/uint32_t in the
    # injected runtime; both are already in desktop.cpp's includes. The runtime
    # itself is generated from the repo copy so there is one implementation.
    runtime = pathlib.Path(__file__).resolve().parent / "runner_effects_console.c"
    destination = engine / "src" / "rr_viewer_effects.c"
    destination.write_text(
        "/* Generated from scripts/runner_effects_console.c by "
        "scripts/gb_engine_patch.py. Edit the repo copy, not this. */\n"
        + runtime.read_text(encoding="utf-8"),
        encoding="utf-8",
    )
    written.append(str(destination.relative_to(engine)))
    return written


def is_applied(engine: pathlib.Path) -> bool:
    """Whether the checkout already carries this patch."""
    try:
        return _MARKER in (engine / "src" / "machine.cpp").read_text(encoding="utf-8")
    except OSError:
        return False
