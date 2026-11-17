#pragma once

// The todo model: a fixed-capacity, allocation-free-after-construction list of
// todo items plus the `cx::Mem<u32>` row count the virtualized list binds.
//
// The model is the single source of truth for the slice. A view never owns item
// text: `text()` returns a non-owning view into the item storage, valid until
// that item is erased or overwritten.
//
// Determinism rules (no allocation, no locale, no hidden state):
//
//   * item capacity and text capacity are fixed at construction, so the item
//     array, the row-count Mem and every item slot live in one allocation made
//     by the constructor; add/toggle/erase never allocate;
//   * `add` rejects empty input and input beyond the item capacity; a text
//     longer than `textCapacity` bytes is truncated at a UTF-8 code point
//     boundary (never in the middle of a sequence);
//   * ids are assigned from a monotonic counter, so the same call sequence
//     produces the same ids on every run and an id is never reused after erase.
//
// Header-only on purpose: the test binary links mol/*.cpp plus app/*/*_ut.cpp,
// so a separate app .cpp would not be part of it (the counter slice has the same
// rule). Every function below is defined inline.

#include <mol/mem/mem.h>
#include <mol/prop/prop.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

class TodoModel {
public:
    // Default capacity of one model: enough for a personal list, small enough
    // that a test can put the model on the stack next to its harness.
    static constexpr u32 defaultItemCapacity = 512;

    // Longest item text, in bytes. A longer input is truncated (see add()).
    static constexpr u32 textCapacity = 64;

    explicit TodoModel(u32 itemCapacity = defaultItemCapacity)
        : storage_()
        , capacity_(itemCapacity)
        , pool_() {
        static_assert(sizeof(Item) >= textCapacity + 8, "Item must hold one full text");

        if (capacity_ == 0) {
            capacity_ = defaultItemCapacity;
        }

        // One allocation for the whole item array; zeroed so every slot starts
        // from a deterministic state. The pool allocation below is the only
        // other one.
        storage_.zero(static_cast<size_t>(capacity_) * sizeof(Item));
        items_ = static_cast<Item*>(storage_.mutData());
        rows_ = pool_.atom<u32>(0u);
    }

    ~TodoModel() = default;

    TodoModel(const TodoModel&) = delete;
    TodoModel& operator=(const TodoModel&) = delete;

    // ---- mutation ---------------------------------------------------------

    // Appends one item. Returns false (and changes nothing) for empty text or a
    // full model. Over-long text is truncated deterministically to textCapacity
    // bytes at a code point boundary.
    bool add(cx::StringView text) noexcept {
        if (text.empty() || count_ >= capacity_) {
            return false;
        }

        u8 stored[textCapacity];
        const u32 length = copyText(text, stored);

        if (length == 0) {
            return false;
        }

        Item& slot = items_[count_];

        for (u32 i = 0; i < length; ++i) {
            slot.text[i] = stored[i];
        }

        slot.id = nextId_++;
        slot.length = length;
        slot.done = false;

        ++count_;
        touch();

        return true;
    }

    // Flips the done flag of an existing item. Returns false for an index out
    // of range; the revision only advances on an actual change.
    bool toggle(u32 index) noexcept {
        if (index >= count_) {
            return false;
        }

        Item& slot = items_[index];

        slot.done = !slot.done;
        touch();

        return true;
    }

    // Removes an item, keeping the order of the rest. Returns false for an
    // index out of range.
    bool erase(u32 index) noexcept {
        if (index >= count_) {
            return false;
        }

        for (u32 i = index; i + 1 < count_; ++i) {
            items_[i] = items_[i + 1];
        }

        --count_;

        // Clear the vacated slot so a later add() cannot inherit a stale id or
        // text from the erased item (storage content is observable through a
        // debugger and through text() for the just-erased index).
        Item& vacant = items_[count_];

        vacant.id = 0;
        vacant.length = 0;
        vacant.done = false;

        touch();

        return true;
    }

    // ---- accessors --------------------------------------------------------

    u32 count() const noexcept {
        return count_;
    }

    u32 capacity() const noexcept {
        return capacity_;
    }

    bool done(u32 index) const noexcept {
        return index < count_ && items_[index].done;
    }

    // Item text, or an empty view for an index out of range.
    cx::StringView text(u32 index) const noexcept {
        if (index >= count_) {
            return cx::StringView();
        }

        return cx::StringView(items_[index].text, items_[index].length);
    }

    // Stable id assigned by add(); 0 for an index out of range.
    u32 id(u32 index) const noexcept {
        return index < count_ ? items_[index].id : 0u;
    }

    // Monotonic mutation counter: incremented by every successful add, toggle
    // (a real flip) and erase.
    u64 revision() const noexcept {
        return revision_;
    }

    // ---- reactive plumbing ------------------------------------------------

    // The row count the list binds through `CX_PROP_MEM(u32, Rows)`. Set (never
    // recomputed) by every mutation, so a mutation is one Mem write.
    cx::Mem<u32>* rowsMem() noexcept {
        return rows_;
    }

    const cx::Mem<u32>* rowsMem() const noexcept {
        return rows_;
    }

    // The pool that owns the row-count Mem. Its allocation counter is the
    // observable "no per-frame pool allocation" signal for the app.
    cx::Pool& memPool() noexcept {
        return pool_;
    }

    const cx::Pool& memPool() const noexcept {
        return pool_;
    }

private:
    struct Item {
        u8 text[textCapacity];
        u32 id;
        u32 length;
        bool done;
    };

    // Copies `text` into `out`, truncating to textCapacity at a code point
    // boundary. Returns the stored length.
    static u32 copyText(const cx::StringView& text, u8* out) noexcept {
        const bool truncated = text.length() > textCapacity;
        size_t stored = truncated ? textCapacity : text.length();

        for (size_t i = 0; i < stored; ++i) {
            out[i] = static_cast<u8>(text[i]);
        }

        if (!truncated) {
            return static_cast<u32>(stored);
        }

        // Back off a truncated multi-byte sequence: drop trailing 0x80..0xBF
        // UTF-8 continuation bytes, then drop a trailing lead byte whose
        // sequence no longer fits. Malformed input stays byte-truncated.
        size_t cut = stored;

        while (cut > 0 && (out[cut - 1] & 0xC0u) == 0x80u) {
            --cut;
        }

        if (cut > 0) {
            const u8 lead = out[cut - 1];
            size_t needed = 1;

            if ((lead & 0xE0u) == 0xC0u) {
                needed = 2;
            } else if ((lead & 0xF0u) == 0xE0u) {
                needed = 3;
            } else if ((lead & 0xF8u) == 0xF0u) {
                needed = 4;
            }

            if (stored - (cut - 1) < needed) {
                cut -= 1;
            }
        }

        return static_cast<u32>(cut);
    }

    void touch() noexcept {
        ++revision_;
        rows_->set(count_);
    }

    stl::Buffer storage_;
    Item* items_ = nullptr;
    u32 capacity_ = 0;
    u32 count_ = 0;
    u32 nextId_ = 1;
    u64 revision_ = 0;
    cx::Pool pool_;
    cx::Mem<u32>* rows_ = nullptr;
};
