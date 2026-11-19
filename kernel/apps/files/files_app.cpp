#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "fs/vfs.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::fs::TtfsStats;
using ttos::fs::Vfs;
using ttos::fs::VfsDirEntry;
using ttos::fs::VfsStat;
using ttos::gui::COLOR_INDIGO_ACCENT;
using ttos::gui::COLOR_STATUS_OK;
using ttos::gui::COLOR_STATUS_STEALTH;
using ttos::gui::COLOR_STATUS_WARN;
using ttos::gui::NotifyLevel;
using ttos::gui::ThemePalette;
using ttos::gui::Wm;
using ttos::ui::App;
using ttos::ui::ButtonKind;
using ttos::ui::CHAR_W;
using ttos::ui::Canvas;
using ttos::ui::LINE_H;
using ttos::ui::LineEdit;
using ttos::ui::MouseEvent;
using ttos::ui::MouseKind;
using ttos::ui::PAD;
using ttos::ui::Rect;
using ttos::ui::ROW_H;
using ttos::ui::Window;

constexpr size_t MAX_ENTRIES = 64;
constexpr size_t SIDEBAR_COUNT = 9;

struct SidebarItem {
    const char* label;
    const char* path;
};

const SidebarItem SIDEBAR_ITEMS[SIDEBAR_COUNT] = {
    {"Home",      "/home"},
    {"Projects",  "/home/projects"},
    {"Documents", "/home/documents"},
    {"Vault",     "/home/vault"},
    {"Apps",      "/apps"},
    {"System",    "/system"},
    {"Programme", "/bin"},
    {"Share",     "/share"},
    {"Tmp",       "/tmp"},
};

enum class ActionMode : uint8_t {
    NONE     = 0,
    NEW_FILE = 1,
    NEW_DIR  = 2,
    RENAME   = 3,
    DELETE   = 4,
};

class FilesApp final : public App {
public:
    FilesApp();
    ~FilesApp() override;

    void on_create(Window& win) override;
    void paint(Canvas& c) override;
    void on_mouse(const MouseEvent& ev) override;
    void on_key(const KeyEvent& ev) override;
    void on_tick(uint64_t now_ms) override;
    void on_resize(int content_w, int content_h) override;
    void on_open_path(const char* abs_path) override;

private:
    Window*      win_;
    VfsDirEntry* entries_;
    size_t       entry_count_;
    int          selected_;
    size_t       scroll_;
    int          last_err_;
    bool         was_unlocked_;
    bool         opened_explicit_;
    bool         dragging_scroll_;

    char         cwd_[Vfs::PATH_MAX];
    char         clipboard_[Vfs::PATH_MAX];
    char         rename_orig_[Vfs::PATH_MAX];
    ActionMode   mode_;
    LineEdit     name_edit_;

    Rect         sidebar_rect() const;
    Rect         toolbar_rect() const;
    Rect         list_rect() const;
    Rect         footer_rect() const;
    Rect         btn_up_rect() const;
    Rect         btn_new_file_rect() const;
    Rect         btn_new_dir_rect() const;
    Rect         btn_rename_rect() const;
    Rect         btn_copy_rect() const;
    Rect         btn_paste_rect() const;
    Rect         btn_delete_rect() const;
    Rect         unlock_btn_rect(const Rect& lr) const;
    Rect         action_edit_rect(const Rect& lr) const;
    Rect         action_ok_rect(const Rect& lr) const;
    Rect         action_cancel_rect(const Rect& lr) const;
    Rect         inline_rename_rect(const Rect& lr, size_t vis_idx) const;

    size_t       visible_rows(const Rect& lr) const;
    bool         cwd_is_initrd() const;
    void         navigate(const char* path, const char* select_name = nullptr);
    void         refresh(const char* select_name = nullptr);
    void         activate_entry(size_t idx);
    void         commit_action();
    void         cancel_action();
    void         paste_clipboard();
};

FilesApp::FilesApp()
    : win_(nullptr),
      entries_(static_cast<VfsDirEntry*>(kzalloc(sizeof(VfsDirEntry) * MAX_ENTRIES))),
      entry_count_(0),
      selected_(-1),
      scroll_(0),
      last_err_(TTOS_OK),
      was_unlocked_(Vfs::is_unlocked()),
      opened_explicit_(false),
      dragging_scroll_(false),
      mode_(ActionMode::NONE) {
    util::str_copy(cwd_, sizeof(cwd_), "/home");
    clipboard_[0] = '\0';
    rename_orig_[0] = '\0';
}

FilesApp::~FilesApp() {
    if (entries_) {
        kfree(entries_);
        entries_ = nullptr;
    }
}

Rect FilesApp::sidebar_rect() const {
    int h = win_ ? win_->content_height() : 480;
    return Rect{PAD, PAD, 132, h - PAD * 2};
}

Rect FilesApp::toolbar_rect() const {
    int w = win_ ? win_->content_width() : 760;
    return Rect{PAD + 142, PAD, w - PAD * 2 - 142, 60};
}

Rect FilesApp::list_rect() const {
    int w = win_ ? win_->content_width() : 760;
    int h = win_ ? win_->content_height() : 480;
    return Rect{PAD + 142, PAD + 68, w - PAD * 2 - 142, h - PAD * 2 - 68 - 34};
}

Rect FilesApp::footer_rect() const {
    int w = win_ ? win_->content_width() : 760;
    int h = win_ ? win_->content_height() : 480;
    return Rect{PAD + 142, h - PAD - 26, w - PAD * 2 - 142, 26};
}

Rect FilesApp::btn_up_rect() const       { Rect t = toolbar_rect(); return Rect{t.x, t.y, 44, 24}; }
Rect FilesApp::btn_new_file_rect() const { Rect t = toolbar_rect(); return Rect{t.x, t.y + 32, 78, 24}; }
Rect FilesApp::btn_new_dir_rect() const  { Rect t = toolbar_rect(); return Rect{t.x + 84, t.y + 32, 84, 24}; }
Rect FilesApp::btn_rename_rect() const   { Rect t = toolbar_rect(); return Rect{t.x + 174, t.y + 32, 92, 24}; }
Rect FilesApp::btn_copy_rect() const     { Rect t = toolbar_rect(); return Rect{t.x + 272, t.y + 32, 78, 24}; }
Rect FilesApp::btn_paste_rect() const    { Rect t = toolbar_rect(); return Rect{t.x + 356, t.y + 32, 84, 24}; }
Rect FilesApp::btn_delete_rect() const   { Rect t = toolbar_rect(); return Rect{t.x + 446, t.y + 32, 82, 24}; }

Rect FilesApp::unlock_btn_rect(const Rect& lr) const {
    return Rect{lr.x + 18, lr.y + 72, 130, 28};
}

Rect FilesApp::action_edit_rect(const Rect& lr) const {
    return Rect{lr.x + 10, lr.y + 6, lr.w - 170, 26};
}

Rect FilesApp::action_ok_rect(const Rect& lr) const {
    return Rect{lr.x + lr.w - 152, lr.y + 7, 70, 24};
}

Rect FilesApp::action_cancel_rect(const Rect& lr) const {
    return Rect{lr.x + lr.w - 76, lr.y + 7, 70, 24};
}

Rect FilesApp::inline_rename_rect(const Rect& lr, size_t vis_idx) const {
    int top_off = 28;
    int ry = lr.y + top_off + static_cast<int>(vis_idx) * ROW_H;
    return Rect{lr.x + 6, ry + 1, lr.w - 230, ROW_H - 2};
}

size_t FilesApp::visible_rows(const Rect& lr) const {
    int top_off = (mode_ == ActionMode::NEW_FILE || mode_ == ActionMode::NEW_DIR || mode_ == ActionMode::DELETE) ? 64 : 28;
    int avail = lr.h - top_off - 4;
    if (avail <= ROW_H) return 1;
    return static_cast<size_t>(avail / ROW_H);
}

bool FilesApp::cwd_is_initrd() const {
    return util::str_eq(cwd_, "/bin") || util::str_starts_with(cwd_, "/bin/") ||
           util::str_eq(cwd_, "/share") || util::str_starts_with(cwd_, "/share/");
}

void FilesApp::on_create(Window& win) {
    win_ = &win;
    if (!opened_explicit_) {
        navigate(Vfs::is_unlocked() ? "/home/projects" : "/bin");
    }
    win_->invalidate();
}

void FilesApp::on_open_path(const char* abs_path) {
    opened_explicit_ = true;
    if (!abs_path || abs_path[0] == '\0') {
        return;
    }
    VfsStat st{};
    if (Vfs::stat(abs_path, &st) == TTOS_OK && st.file_type != fs::VFS_TYPE_DIR) {
        char parent[Vfs::PATH_MAX];
        util::dirname_copy(abs_path, parent, sizeof(parent));
        navigate(parent, util::basename_ptr(abs_path));
    } else {
        navigate(abs_path);
    }
}

void FilesApp::navigate(const char* path, const char* select_name) {
    mode_ = ActionMode::NONE;
    util::str_copy(cwd_, sizeof(cwd_), path ? path : "/");
    scroll_ = 0;
    selected_ = -1;
    refresh(select_name);
}

void FilesApp::refresh(const char* select_name) {
    entry_count_ = 0;
    if (!entries_) {
        last_err_ = TTOS_ERR_NOMEM;
        return;
    }
    size_t cnt = 0;
    last_err_ = Vfs::list(cwd_, entries_, MAX_ENTRIES, &cnt);
    if (last_err_ == TTOS_OK) {
        entry_count_ = cnt;
        if (select_name && select_name[0] != '\0') {
            selected_ = -1;
            for (size_t i = 0; i < entry_count_; ++i) {
                if (util::str_eq(entries_[i].name, select_name)) {
                    selected_ = static_cast<int>(i);
                    break;
                }
            }
        } else if (selected_ >= static_cast<int>(entry_count_)) {
            selected_ = static_cast<int>(entry_count_) - 1;
        }
    } else {
        selected_ = -1;
    }
    if (win_) {
        win_->invalidate();
    }
}

void FilesApp::activate_entry(size_t idx) {
    if (idx >= entry_count_) {
        return;
    }
    const VfsDirEntry& ent = entries_[idx];
    char full_path[Vfs::PATH_MAX];
    util::join_path(cwd_, ent.name, full_path, sizeof(full_path));

    if (ent.file_type == fs::VFS_TYPE_DIR) {
        navigate(full_path);
    } else if (util::ends_with_ci(ent.name, ".elf")) {
        Wm::launch("term", full_path);
    } else {
        Wm::open_path(full_path);
    }
}

void FilesApp::commit_action() {
    if (mode_ == ActionMode::NEW_FILE || mode_ == ActionMode::NEW_DIR) {
        const char* name = name_edit_.text();
        if (!name || name[0] == '\0') {
            Wm::notify(NotifyLevel::WARN, "Name darf nicht leer sein");
            return;
        }
        char full[Vfs::PATH_MAX];
        util::join_path(cwd_, name, full, sizeof(full));
        int rc = (mode_ == ActionMode::NEW_DIR) ? Vfs::mkdir(full) : Vfs::write_all(full, "", 0);
        if (rc != TTOS_OK) {
            Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
            return;
        }
        char keep[64];
        util::str_copy(keep, sizeof(keep), name);
        mode_ = ActionMode::NONE;
        refresh(keep);
        return;
    }
    if (mode_ == ActionMode::RENAME) {
        const char* name = name_edit_.text();
        if (!name || name[0] == '\0') {
            Wm::notify(NotifyLevel::WARN, "Name darf nicht leer sein");
            return;
        }
        char dst[Vfs::PATH_MAX];
        util::join_path(cwd_, name, dst, sizeof(dst));
        if (util::str_eq(rename_orig_, dst)) {
            mode_ = ActionMode::NONE;
            if (win_) win_->invalidate();
            return;
        }
        int rc = Vfs::rename(rename_orig_, dst);
        if (rc != TTOS_OK) {
            Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
            return;
        }
        char keep[64];
        util::str_copy(keep, sizeof(keep), name);
        mode_ = ActionMode::NONE;
        refresh(keep);
        return;
    }
    if (mode_ == ActionMode::DELETE) {
        if (selected_ >= 0 && static_cast<size_t>(selected_) < entry_count_) {
            char full[Vfs::PATH_MAX];
            util::join_path(cwd_, entries_[selected_].name, full, sizeof(full));
            int rc = Vfs::remove(full);
            if (rc != TTOS_OK) {
                Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
            }
        }
        mode_ = ActionMode::NONE;
        refresh();
    }
}

void FilesApp::cancel_action() {
    mode_ = ActionMode::NONE;
    if (win_) {
        win_->invalidate();
    }
}

void FilesApp::paste_clipboard() {
    if (clipboard_[0] == '\0') {
        return;
    }
    const char* base = util::basename_ptr(clipboard_);
    char dst[Vfs::PATH_MAX];
    util::join_path(cwd_, base, dst, sizeof(dst));

    VfsStat st{};
    if (Vfs::stat(dst, &st) == TTOS_OK) {
        const char* ext = util::extname_ptr(base);
        char stem[64];
        util::str_copy(stem, sizeof(stem), base);
        if (ext) {
            size_t sl = util::str_len(stem);
            size_t el = util::str_len(ext);
            if (sl > el + 1) {
                stem[sl - el - 1] = '\0';
            }
        }
        for (int n = 1; n <= 20; ++n) {
            char cand_name[64];
            size_t p = util::str_copy(cand_name, sizeof(cand_name), stem);
            p = util::str_append(cand_name, p, sizeof(cand_name), "_kopie");
            if (n > 1) {
                p = util::str_append_uint(cand_name, p, sizeof(cand_name), static_cast<uint64_t>(n));
            }
            if (ext) {
                p = util::str_append_char(cand_name, p, sizeof(cand_name), '.');
                util::str_append(cand_name, p, sizeof(cand_name), ext);
            }
            util::join_path(cwd_, cand_name, dst, sizeof(dst));
            if (Vfs::stat(dst, &st) != TTOS_OK) {
                break;
            }
        }
    }

    int rc = Vfs::copy(clipboard_, dst);
    if (rc != TTOS_OK) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return;
    }
    Wm::notify(NotifyLevel::OK, "Eingefuegt");
    refresh(util::basename_ptr(dst));
}

void FilesApp::paint(Canvas& c) {
    const ThemePalette& theme = c.theme();
    int cw = c.width();
    int ch = c.height();
    c.fill_rect(0, 0, cw, ch, theme.win_bg);

    // Sidebar
    Rect sr = sidebar_rect();
    ui::draw_panel(c, sr);
    for (size_t i = 0; i < SIDEBAR_COUNT; ++i) {
        Rect r{sr.x + 6, sr.y + 8 + static_cast<int>(i) * (ROW_H + 2), sr.w - 12, ROW_H};
        bool sel = util::str_eq(cwd_, SIDEBAR_ITEMS[i].path);
        ui::draw_list_row(c, r, SIDEBAR_ITEMS[i].label, nullptr, sel, 0);
    }

    // Toolbar
    bool ro_dir = cwd_is_initrd() || (last_err_ == TTOS_ERR_LOCKED);
    bool has_sel = (selected_ >= 0 && static_cast<size_t>(selected_) < entry_count_);
    bool sel_file = has_sel && (entries_[selected_].file_type != fs::VFS_TYPE_DIR);
    bool sel_ro = has_sel && (entries_[selected_].inode_id == 0);

    ui::draw_button(c, btn_up_rect(), "..", ButtonKind::SECONDARY, !util::str_eq(cwd_, "/"));
    Rect tb = toolbar_rect();
    ui::draw_label(c, tb.x + 54, tb.y + 4, cwd_, false, true);

    ui::draw_button(c, btn_new_file_rect(), "+ Datei", ButtonKind::SECONDARY, !ro_dir);
    ui::draw_button(c, btn_new_dir_rect(), "+ Ordner", ButtonKind::SECONDARY, !ro_dir);
    ui::draw_button(c, btn_rename_rect(), "Umbenennen", ButtonKind::SECONDARY, has_sel && !sel_ro && !ro_dir);
    ui::draw_button(c, btn_copy_rect(), "Kopieren", ButtonKind::SECONDARY, sel_file);
    ui::draw_button(c, btn_paste_rect(), "Einfuegen", ButtonKind::SECONDARY, !ro_dir && clipboard_[0] != '\0');
    ui::draw_button(c, btn_delete_rect(), "Loeschen", ButtonKind::DANGER, has_sel && !sel_ro && !ro_dir);

    // Main list panel
    Rect lr = list_rect();
    ui::draw_panel(c, lr);

    if (last_err_ == TTOS_ERR_LOCKED) {
        ui::draw_label(c, lr.x + 18, lr.y + 20, "TTFS Volume ist gesperrt.", false, true);
        ui::draw_label(c, lr.x + 18, lr.y + 44, "Bitte entsperren, um verschluesselte Dateien anzuzeigen.", true, false);
        ui::draw_button(c, unlock_btn_rect(lr), "Entsperren", ButtonKind::PRIMARY, true);
    } else if (last_err_ != TTOS_OK) {
        ui::draw_label(c, lr.x + 18, lr.y + 20, Vfs::strerror(last_err_), false, true);
    } else {
        int top_off = 28;
        if (mode_ == ActionMode::NEW_FILE || mode_ == ActionMode::NEW_DIR) {
            ui::draw_line_edit(c, action_edit_rect(lr), name_edit_, true,
                               mode_ == ActionMode::NEW_DIR ? "Ordnername..." : "Dateiname...", false);
            ui::draw_button(c, action_ok_rect(lr), "Erstellen", ButtonKind::PRIMARY, true);
            ui::draw_button(c, action_cancel_rect(lr), "Abbr.", ButtonKind::SECONDARY, true);
            top_off = 64;
        } else if (mode_ == ActionMode::DELETE && has_sel) {
            char msg[96];
            size_t p = util::str_copy(msg, sizeof(msg), "Wirklich loeschen: ");
            util::str_append(msg, p, sizeof(msg), entries_[selected_].name);
            ui::draw_label(c, lr.x + 12, lr.y + 10, msg, false, true);
            ui::draw_button(c, action_ok_rect(lr), "Loeschen", ButtonKind::DANGER, true);
            ui::draw_button(c, action_cancel_rect(lr), "Abbr.", ButtonKind::SECONDARY, true);
            top_off = 64;
        }

        // Column header
        int hy = lr.y + top_off - 22;
        ui::draw_label(c, lr.x + 14, hy, "Name", true, true);
        ui::draw_label(c, lr.x + lr.w - 208, hy, "Typ", true, true);
        ui::draw_label(c, lr.x + lr.w - 134, hy, "Groesse", true, true);
        ui::draw_separator(c, lr.x + 6, lr.y + top_off - 4, lr.w - 12);

        size_t vis = visible_rows(lr);
        if (scroll_ > entry_count_) scroll_ = 0;

        if (entry_count_ == 0) {
            ui::draw_label(c, lr.x + 16, lr.y + top_off + 12, "(Verzeichnis ist leer)", true, false);
        } else {
            for (size_t i = 0; i < vis && (scroll_ + i) < entry_count_; ++i) {
                size_t idx = scroll_ + i;
                const VfsDirEntry& ent = entries_[idx];
                int ry = lr.y + top_off + static_cast<int>(i) * ROW_H;
                Rect rr{lr.x + 6, ry, lr.w - 22, ROW_H};
                bool sel = (static_cast<int>(idx) == selected_);

                if (mode_ == ActionMode::RENAME && sel) {
                    ui::draw_line_edit(c, inline_rename_rect(lr, i), name_edit_, true, "", false);
                    continue;
                }

                uint32_t tag = (ent.file_type == fs::VFS_TYPE_DIR)
                    ? COLOR_INDIGO_ACCENT
                    : ((ent.permissions & fs::VFS_PERM_VAULT_ENC) ? COLOR_STATUS_STEALTH : theme.accent);
                ui::draw_list_row(c, rr, ent.name, nullptr, sel, tag);

                const char* tstr = "FILE";
                if (ent.file_type == fs::VFS_TYPE_DIR) tstr = "DIR";
                else if (ent.file_type == fs::VFS_TYPE_APP) tstr = "APP";
                else if (ent.file_type == fs::VFS_TYPE_LINK) tstr = "LINK";
                ui::draw_label(c, lr.x + lr.w - 208, ry + 4, tstr, true, false);

                if (ent.file_type != fs::VFS_TYPE_DIR) {
                    char sz[24];
                    util::format_bytes(sz, sizeof(sz), ent.size_bytes);
                    ui::draw_label(c, lr.x + lr.w - 134, ry + 4, sz, true, false);
                } else {
                    ui::draw_label(c, lr.x + lr.w - 134, ry + 4, "-", true, false);
                }

                bool is_ro = (ent.inode_id == 0) || cwd_is_initrd();
                if (is_ro) {
                    ui::draw_badge(c, lr.x + lr.w - 58, ry + 3, "RO", COLOR_STATUS_WARN);
                } else if (ent.permissions & fs::VFS_PERM_VAULT_ENC) {
                    ui::draw_badge(c, lr.x + lr.w - 66, ry + 3, "ENC", COLOR_STATUS_STEALTH);
                }
            }
        }

        Rect sb{lr.x + lr.w - 12, lr.y + top_off, 8, lr.h - top_off - 4};
        ui::draw_scrollbar(c, sb, entry_count_, vis, scroll_);
    }

    // Footer status bar
    Rect fr = footer_rect();
    TtfsStats fst = Vfs::stats();
    char fbuf[128];
    size_t fp = util::str_copy(fbuf, sizeof(fbuf), "Eintraege: ");
    fp = util::str_append_uint(fbuf, fp, sizeof(fbuf), entry_count_);
    fp = util::str_append(fbuf, fp, sizeof(fbuf), "  |  TTFS Bloecke: ");
    fp = util::str_append_uint(fbuf, fp, sizeof(fbuf), fst.used_blocks);
    fp = util::str_append(fbuf, fp, sizeof(fbuf), "/");
    util::str_append_uint(fbuf, fp, sizeof(fbuf), fst.total_blocks);
    ui::draw_label(c, fr.x, fr.y + 4, fbuf, true, false);

    if (clipboard_[0] != '\0') {
        char cbuf[80];
        size_t cp = util::str_copy(cbuf, sizeof(cbuf), "Zwischenablage: ");
        util::str_append(cbuf, cp, sizeof(cbuf), util::basename_ptr(clipboard_));
        ui::draw_label(c, fr.x + fr.w - 250, fr.y + 4, cbuf, false, false);
    }
}

void FilesApp::on_mouse(const MouseEvent& ev) {
    Rect lr = list_rect();
    int top_off = (mode_ == ActionMode::NEW_FILE || mode_ == ActionMode::NEW_DIR || mode_ == ActionMode::DELETE) ? 64 : 28;
    size_t vis = visible_rows(lr);

    if (ev.kind == MouseKind::WHEEL && ui::rect_contains(lr, ev.x, ev.y)) {
        if (ev.wheel > 0) {
            scroll_ = (scroll_ >= 2) ? (scroll_ - 2) : 0;
        } else if (ev.wheel < 0 && entry_count_ > vis) {
            scroll_ = (scroll_ + 2 <= entry_count_ - vis) ? (scroll_ + 2) : (entry_count_ - vis);
        }
        if (win_) win_->invalidate();
        return;
    }

    Rect sb{lr.x + lr.w - 14, lr.y + top_off, 12, lr.h - top_off - 4};
    if (ev.kind == MouseKind::UP && (ev.button & ui::MOUSE_LEFT)) {
        dragging_scroll_ = false;
    }
    if ((ev.kind == MouseKind::DOWN && (ev.button & ui::MOUSE_LEFT) && ui::rect_contains(sb, ev.x, ev.y)) ||
        (ev.kind == MouseKind::MOVE && dragging_scroll_)) {
        dragging_scroll_ = true;
        scroll_ = ui::scrollbar_first_for(sb, entry_count_, vis, ev.y);
        if (win_) win_->invalidate();
        return;
    }

    if (ev.kind != MouseKind::DOWN || !(ev.button & ui::MOUSE_LEFT)) {
        return;
    }

    // Sidebar clicks
    Rect sr = sidebar_rect();
    if (ui::rect_contains(sr, ev.x, ev.y)) {
        for (size_t i = 0; i < SIDEBAR_COUNT; ++i) {
            Rect r{sr.x + 6, sr.y + 8 + static_cast<int>(i) * (ROW_H + 2), sr.w - 12, ROW_H};
            if (ui::rect_contains(r, ev.x, ev.y)) {
                navigate(SIDEBAR_ITEMS[i].path);
                return;
            }
        }
        return;
    }

    // Toolbar clicks
    if (ui::rect_contains(btn_up_rect(), ev.x, ev.y)) {
        if (!util::str_eq(cwd_, "/")) {
            char parent[Vfs::PATH_MAX];
            util::dirname_copy(cwd_, parent, sizeof(parent));
            navigate(parent);
        }
        return;
    }

    bool ro_dir = cwd_is_initrd() || (last_err_ == TTOS_ERR_LOCKED);
    bool has_sel = (selected_ >= 0 && static_cast<size_t>(selected_) < entry_count_);
    bool sel_file = has_sel && (entries_[selected_].file_type != fs::VFS_TYPE_DIR);
    bool sel_ro = has_sel && (entries_[selected_].inode_id == 0);

    if (!ro_dir && ui::rect_contains(btn_new_file_rect(), ev.x, ev.y)) {
        mode_ = ActionMode::NEW_FILE;
        name_edit_.set_text("neu.txt");
        if (win_) win_->invalidate();
        return;
    }
    if (!ro_dir && ui::rect_contains(btn_new_dir_rect(), ev.x, ev.y)) {
        mode_ = ActionMode::NEW_DIR;
        name_edit_.set_text("neuer_ordner");
        if (win_) win_->invalidate();
        return;
    }
    if (has_sel && !sel_ro && !ro_dir && ui::rect_contains(btn_rename_rect(), ev.x, ev.y)) {
        mode_ = ActionMode::RENAME;
        util::join_path(cwd_, entries_[selected_].name, rename_orig_, sizeof(rename_orig_));
        name_edit_.set_text(entries_[selected_].name);
        if (win_) win_->invalidate();
        return;
    }
    if (sel_file && ui::rect_contains(btn_copy_rect(), ev.x, ev.y)) {
        util::join_path(cwd_, entries_[selected_].name, clipboard_, sizeof(clipboard_));
        Wm::notify(NotifyLevel::INFO, "Datei kopiert");
        if (win_) win_->invalidate();
        return;
    }
    if (!ro_dir && clipboard_[0] != '\0' && ui::rect_contains(btn_paste_rect(), ev.x, ev.y)) {
        paste_clipboard();
        return;
    }
    if (has_sel && !sel_ro && !ro_dir && ui::rect_contains(btn_delete_rect(), ev.x, ev.y)) {
        mode_ = ActionMode::DELETE;
        if (win_) win_->invalidate();
        return;
    }

    if (last_err_ == TTOS_ERR_LOCKED) {
        if (ui::rect_contains(unlock_btn_rect(lr), ev.x, ev.y)) {
            Wm::show_unlock_dialog();
        }
        return;
    }

    if (mode_ == ActionMode::NEW_FILE || mode_ == ActionMode::NEW_DIR) {
        if (ui::rect_contains(action_edit_rect(lr), ev.x, ev.y)) {
            ui::line_edit_click(name_edit_, action_edit_rect(lr), ev.x);
            if (win_) win_->invalidate();
            return;
        }
        if (ui::rect_contains(action_ok_rect(lr), ev.x, ev.y)) {
            commit_action();
            return;
        }
        if (ui::rect_contains(action_cancel_rect(lr), ev.x, ev.y)) {
            cancel_action();
            return;
        }
    } else if (mode_ == ActionMode::DELETE) {
        if (ui::rect_contains(action_ok_rect(lr), ev.x, ev.y)) {
            commit_action();
            return;
        }
        if (ui::rect_contains(action_cancel_rect(lr), ev.x, ev.y)) {
            cancel_action();
            return;
        }
    }

    // List row hit test
    if (ui::rect_contains(lr, ev.x, ev.y) && ev.y >= lr.y + top_off) {
        size_t row = static_cast<size_t>((ev.y - (lr.y + top_off)) / ROW_H);
        size_t idx = scroll_ + row;
        if (mode_ == ActionMode::RENAME && static_cast<int>(idx) == selected_) {
            Rect ir = inline_rename_rect(lr, row);
            if (ui::rect_contains(ir, ev.x, ev.y)) {
                ui::line_edit_click(name_edit_, ir, ev.x);
                if (win_) win_->invalidate();
                return;
            }
        }
        if (idx < entry_count_) {
            mode_ = ActionMode::NONE;
            selected_ = static_cast<int>(idx);
            if (ev.clicks >= 2) {
                activate_entry(idx);
                return;
            }
            if (win_) win_->invalidate();
        }
    }
}

void FilesApp::on_key(const KeyEvent& ev) {
    if (!ev.pressed) {
        return;
    }
    if (mode_ == ActionMode::NEW_FILE || mode_ == ActionMode::NEW_DIR || mode_ == ActionMode::RENAME) {
        if (ev.special == KeySpecial::ENTER) {
            commit_action();
            return;
        }
        if (ev.special == KeySpecial::ESCAPE) {
            cancel_action();
            return;
        }
        if (name_edit_.handle_key(ev) && win_) {
            win_->invalidate();
        }
        return;
    }
    if (mode_ == ActionMode::DELETE) {
        if (ev.special == KeySpecial::ENTER) {
            commit_action();
        } else if (ev.special == KeySpecial::ESCAPE) {
            cancel_action();
        }
        return;
    }

    if (ev.special == KeySpecial::UP && selected_ > 0) {
        --selected_;
        if (static_cast<size_t>(selected_) < scroll_) {
            scroll_ = static_cast<size_t>(selected_);
        }
        if (win_) win_->invalidate();
    } else if (ev.special == KeySpecial::DOWN && static_cast<size_t>(selected_ + 1) < entry_count_) {
        ++selected_;
        size_t vis = visible_rows(list_rect());
        if (static_cast<size_t>(selected_) >= scroll_ + vis) {
            scroll_ = static_cast<size_t>(selected_) - vis + 1;
        }
        if (win_) win_->invalidate();
    } else if (ev.special == KeySpecial::ENTER && selected_ >= 0) {
        activate_entry(static_cast<size_t>(selected_));
    } else if (ev.special == KeySpecial::BACKSPACE && !util::str_eq(cwd_, "/")) {
        char parent[Vfs::PATH_MAX];
        util::dirname_copy(cwd_, parent, sizeof(parent));
        navigate(parent);
    }
}

void FilesApp::on_tick(uint64_t) {
    bool now_unlocked = Vfs::is_unlocked();
    if (now_unlocked != was_unlocked_) {
        was_unlocked_ = now_unlocked;
        refresh();
    }
}

void FilesApp::on_resize(int, int) {
    if (win_) {
        win_->invalidate();
    }
}

} // namespace

App* create_files_app() {
    return new FilesApp();
}

} // namespace ttos::apps
