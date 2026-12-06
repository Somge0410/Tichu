#include "table_window.h"

#include "artwork_ids.h"
#include "call_sound.h"
#include "cards.h"
#include "game.h"
#include "lookahead_policy.h"

#include <objidl.h>
#include <gdiplus.h>
#include <windowsx.h>
#include <algorithm>
#include <functional>
#include <future>
#include <stdexcept>
#include <utility>

namespace table {
namespace {
struct WindowClosed {};

// Runs a bot's decisions on a worker thread while the window keeps answering input and repainting. The game
// waits for each decision as before, so the bot reads only state that nothing changes meanwhile.
class ThinkingBot final : public PlayerController {
public:
    ThinkingBot(PlayerController& bot, std::function<void()> pump) : bot_(bot), pump_(std::move(pump)) {}
    void on_event(const GameKnowlege& view, const GameEvent& event) override { bot_.on_event(view, event); }
    std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal, MoveOpportunity window,
                            bool can_call_peyman) override {
        return think([&] { return bot_.choose_move(view, legal, window, can_call_peyman); });
    }
    std::array<CardStack, 3> choose_exchange(const GameKnowlege& view) override {
        return think([&] { return bot_.choose_exchange(view); });
    }
    bool call_peyman(const GameKnowlege& view, CallWindow window) override {
        return think([&] { return bot_.call_peyman(view, window); });
    }
    std::optional<CardType> choose_wish(const GameKnowlege& view) override {
        return think([&] { return bot_.choose_wish(view); });
    }
    PlayerID choose_dragon_recipient(const GameKnowlege& view) override {
        return think([&] { return bot_.choose_dragon_recipient(view); });
    }

private:
    struct Event {
        HANDLE handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~Event() {
            if (handle) CloseHandle(handle);
        }
    };
    template <class Work>
    auto think(const Work& work) {
        // Declared before the decision, the event outlives the worker that sets it, even if the window closes.
        Event done;
        if (!done.handle) return work();
        auto decision = std::async(std::launch::async, [&] {
            // Signals on return and on an exception alike, so the wait below always ends.
            struct Signal {
                HANDLE handle;
                ~Signal() { SetEvent(handle); }
            } signal{done.handle};
            return work();
        });
        while (MsgWaitForMultipleObjectsEx(1, &done.handle, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) !=
               WAIT_OBJECT_0)
            pump_();
        return decision.get();
    }
    PlayerController& bot_;
    std::function<void()> pump_;
};

std::unique_ptr<Gdiplus::Bitmap> load_image_resource(HINSTANCE instance, int id) {
    const auto resource = FindResourceW(instance, MAKEINTRESOURCEW(id), RT_RCDATA);
    const auto size = SizeofResource(instance, resource);
    const void* data = LockResource(LoadResource(instance, resource));
    if (!data || !size)
        throw std::runtime_error("The table artwork is missing.");
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)))
        throw std::bad_alloc();
    ULONG written = 0;
    LARGE_INTEGER start{};
    const bool ready = SUCCEEDED(stream->Write(data, size, &written)) && written == size &&
                       SUCCEEDED(stream->Seek(start, STREAM_SEEK_SET, nullptr));
    std::unique_ptr<Gdiplus::Bitmap> copy;
    if (ready) {
        Gdiplus::Bitmap source(stream);
        if (source.GetLastStatus() == Gdiplus::Ok) {
            copy.reset(source.Clone(0, 0, static_cast<INT>(source.GetWidth()),
                                    static_cast<INT>(source.GetHeight()), PixelFormat32bppPARGB));
        }
    }
    stream->Release();
    if (!copy || copy->GetLastStatus() != Gdiplus::Ok)
        throw std::runtime_error("Could not read the table artwork.");
    return copy;
}

SuitImages load_suit_images(HINSTANCE instance, int id) {
    auto sheet = load_image_resource(instance, id);
    const int w = static_cast<int>(sheet->GetWidth()) / 2;
    const int h = static_cast<int>(sheet->GetHeight()) / 2;
    SuitImages images;
    // Each sheet follows deck order: blue and green on top, red and black below.
    for (int suit = Blue; suit <= Black; ++suit) {
        images[suit].reset(sheet->Clone((suit % 2) * w, (suit / 2) * h, w, h, PixelFormat32bppPARGB));
        if (!images[suit] || images[suit]->GetLastStatus() != Gdiplus::Ok)
            throw std::runtime_error("Could not load the four-suit artwork.");
    }
    return images;
}

void dispatch(MSG& message) {
    if (message.message == WM_QUIT)
        throw WindowClosed{};
    TranslateMessage(&message);
    DispatchMessageW(&message);
}

constexpr unsigned playback_delay(TableSpeed speed, unsigned milliseconds, bool bomb_window) {
    if (speed == TableSpeed::Fast)
        return bomb_window ? 700u : 0u;
    const auto normal = bomb_window ? std::max(milliseconds, 1100u) : milliseconds;
    return speed == TableSpeed::Slow ? 2 * normal : normal;
}

bool same_play(const MoveInfo& a, const MoveInfo& b) {
    return a.cards == b.cards && a.type == b.type && a.beat_value == b.beat_value && a.length == b.length;
}
} // namespace

std::wstring seat_name(PlayerID seat) {
    static const wchar_t* const names[] = {L"You", L"Cyrus", L"Darius", L"Xerxes"};
    return names[seat];
}

std::wstring rank_name(int rank) {
    switch (rank) {
    case 11:
        return L"J";
    case 12:
        return L"Q";
    case 13:
        return L"K";
    case 14:
        return L"A";
    default:
        return std::to_wstring(rank);
    }
}

const SpecialCardLabel& special_card_label(Cards card) {
    static constexpr SpecialCardLabel companion{L"Yār", L"یار", L"Y"};
    static constexpr SpecialCardLabel wish{L"Ārezu", L"آرزو", L"1"};
    static constexpr SpecialCardLabel dragon{L"Azhdahā", L"اژدها", L"Az"};
    static constexpr SpecialCardLabel simurgh{L"Simurgh", L"سیمرغ", L"Si"};
    switch (card) {
    case Cards::Dog: return companion;
    case Cards::Mahjong: return wish;
    case Cards::Dragon: return dragon;
    case Cards::Phoenix: return simurgh;
    default: throw std::invalid_argument("Expected a special card");
    }
}

std::wstring card_name(Cards card) {
    const auto suit = color(card);
    if (suit == None) return special_card_label(card).name;
    static const wchar_t* const suits[] = {L"Blue ", L"Green ", L"Red ", L"Black "};
    return suits[suit] + rank_name(static_cast<int>(get_CardType(card)));
}

std::wstring describe(const MoveInfo& move, const MoveInfo* preceding) {
    static const wchar_t* const names[] = {L"Single",   L"Pair",          L"Triple", L"Full house",
                                           L"Straight", L"Pair sequence", L"Bomb"};
    if (!move.cards)
        return L"Pass";
    const bool phoenix = (move.cards & cardBit(Cards::Phoenix)) != 0;
    if (move.type == MoveType::Single && !phoenix)
        return card_name(static_cast<Cards>(lsb(move.cards)));
    if (move.type == MoveType::Single) {
        const int base = preceding ? (preceding->length ? static_cast<int>(preceding->beat_value) : 1)
                                   : static_cast<int>(move.beat_value);
        return card_name(Cards::Phoenix) + L" " + std::to_wstring(base) + L".5";
    }
    std::wstring result = names[move.type];
    const int rank = static_cast<int>(move.beat_value);
    const bool run = move.type == MoveType::Straight || move.type == MoveType::PairSequence ||
                     (move.type == MoveType::Bomb && move.length > 4);
    result += move.type == MoveType::FullHouse ? L" \u00b7 triple " : L" \u00b7 ";
    result += rank_name(rank);
    if (run) {
        const int ranks = move.type == MoveType::PairSequence ? move.length / 2 : move.length;
        result += L"\u2013" + rank_name(rank + ranks - 1);
    }
    if (phoenix)
        result += L" \u00b7 " + card_name(Cards::Phoenix) + L" = " + rank_name(static_cast<int>(move.cards >> 60));
    return result;
}

TableWindow::TableWindow(BotCatalog& bots)
    : bots_(bots), bot_id_(bots.default_id()), rating_file_(default_rating_file()) {
    rating_ = load_rating(rating_file_);
}
TableWindow::~TableWindow() {
    if (IsWindow(window_)) {
        SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
        DestroyWindow(window_);
    }
    frame_.canvas.reset();
    if (frame_.dib) DeleteObject(frame_.dib);
}

void TableWindow::load_artwork(HINSTANCE instance) {
    dragon_ = load_image_resource(instance, IDR_DRAGON);
    court_ = {load_suit_images(instance, IDR_COURT_JACK), load_suit_images(instance, IDR_COURT_QUEEN),
              load_suit_images(instance, IDR_COURT_KING)};
    simurgh_ = load_image_resource(instance, IDR_SIMURGH);
    saluki_ = load_image_resource(instance, IDR_SALUKI);
    cypress_ = load_image_resource(instance, IDR_CYPRESS);
    carpet_ = load_image_resource(instance, IDR_CARPET);
    seat_emblems_[0] = load_image_resource(instance, IDR_CYRUS);
    seat_emblems_[1] = load_image_resource(instance, IDR_DARIUS);
    seat_emblems_[2] = load_image_resource(instance, IDR_XERXES);
    card_paper_ = load_image_resource(instance, IDR_CARD_PAPER);
    floral_divider_ = load_image_resource(instance, IDR_FLORAL_DIVIDER);
    suit_papers_ = load_suit_images(instance, IDR_SUIT_PAPERS);
}

void TableWindow::run(HINSTANCE instance, int show) {
    load_artwork(instance);
    WNDCLASSW wc{};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_PERSIAN_TABLE));
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = L"ChaharToranjTableWindow";
    if (!RegisterClassW(&wc))
        throw std::runtime_error("Could not register the table window.");
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int width = std::min(1260L, (work.right - work.left) * 95 / 100);
    const int height = std::min(860L, (work.bottom - work.top) * 94 / 100);
    if (!CreateWindowExW(0, wc.lpszClassName, L"Chahar Toranj", WS_OVERLAPPEDWINDOW,
                         work.left + (work.right - work.left - width) / 2,
                         work.top + (work.bottom - work.top - height) / 2, width, height, nullptr, nullptr,
                         instance, this))
        throw std::runtime_error("Could not open the table.");
    ShowWindow(window_, show);
    try {
        for (;;) {
            bots_.refresh();
            ask(Screen::Lobby);
            bots_.refresh();
            const auto& selection = bots_.get(bot_id_);
            const auto model = selection.model;
            // Table bots search endgames, which the ladder's direct matches leave out.
            rated_bots_.reset();
            if (selection.rating)
                rated_bots_ = selection.rating->elo + (model ? table_search_elo : 0);
            match_change_ = 0;
            Game game;
            game.set_controller(0, this);
            const auto search = toranj_ai::table_search();
            std::array<toranj_ai::LookaheadPolicy, 3> bots = {
                toranj_ai::LookaheadPolicy(model.get(), search), toranj_ai::LookaheadPolicy(model.get(), search),
                toranj_ai::LookaheadPolicy(model.get(), search)};
            const auto pump = [this] { pump_messages(); };
            std::array<ThinkingBot, 3> thinking = {ThinkingBot(bots[0], pump), ThinkingBot(bots[1], pump),
                                                   ThinkingBot(bots[2], pump)};
            if (model) {
                for (int seat = 1; seat < 4; ++seat) game.set_controller(seat, &thinking[seat - 1]);
            }
            view_ = &game.get_player_knowledge(0);
            round_ = 0;
            game.play_to(limit_);
            ask(Screen::MatchEnd);
            view_ = nullptr;
            entries_.clear();
        }
    } catch (const WindowClosed&) {
    }
}

LRESULT CALLBACK TableWindow::window_proc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<TableWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<TableWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
        return DefWindowProcW(window, msg, w, l);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        self->paint(dc);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(l);
        info->ptMinTrackSize = {740, 515};
        return 0;
    }
    case WM_MOUSEMOVE: {
        const auto target = self->hit_test(GET_X_LPARAM(l), GET_Y_LPARAM(l));
        if (!(target == self->hover_)) {
            self->hover_ = target;
            InvalidateRect(window, nullptr, FALSE);
        }
        SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(target.action == Action::None ? 32512 : 32649)));
        return 0;
    }
    case WM_LBUTTONDOWN:
        self->pressed_ = self->hit_test(GET_X_LPARAM(l), GET_Y_LPARAM(l));
        return 0;
    case WM_LBUTTONUP: {
        const auto target = self->hit_test(GET_X_LPARAM(l), GET_Y_LPARAM(l));
        if (target == self->pressed_)
            self->activate(target);
        self->pressed_ = {};
        return 0;
    }
    case WM_KEYDOWN:
        if (w == VK_ESCAPE && self->overlay_ != Action::None)
            self->activate({self->overlay_});
        else if (w == VK_ESCAPE && self->bot_menu_)
            self->activate({Action::BotMenu});
        return 0;
    case WM_DESTROY:
        self->closed_ = true;
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, msg, w, l);
    }
}

Target TableWindow::hit_test(int x, int y) const {
    const float px = x / scale_, py = (y - origin_y_) / scale_;
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
        if (px >= it->x && px < it->x + it->w && py >= it->y && py < it->y + it->h)
            return it->target;
    }
    return {};
}

void TableWindow::redraw() {
    InvalidateRect(window_, nullptr, FALSE);
    UpdateWindow(window_);
}

int TableWindow::ask(Screen screen) {
    screen_ = screen;
    hover_ = pressed_ = {};
    answer_.reset();
    suggestion_ = {};
    if (screen == Screen::Turn || screen == Screen::Bomb)
        match_selection();
    if (std::exchange(advice_requested_, false) && can_suggest())
        suggest();
    redraw();
    while (!answer_) {
        MSG msg;
        if (closed_ || GetMessageW(&msg, nullptr, 0, 0) <= 0)
            throw WindowClosed{};
        dispatch(msg);
    }
    screen_ = Screen::Watching;
    suggestion_ = {};
    hits_.clear();
    pressed_ = hover_ = {};
    const int choice = *answer_;
    answer_.reset();
    return choice;
}

void TableWindow::pump_messages() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        dispatch(msg);
    if (closed_) throw WindowClosed{};
}

void TableWindow::pace(unsigned milliseconds, bool bomb_window) {
    const auto start = GetTickCount64();
    for (;;) {
        pump_messages();
        const auto now = GetTickCount64();
        const auto end = start + playback_delay(speed_, milliseconds, bomb_window);
        const bool reading = overlay_ != Action::None;
        if (!reading && (now >= end || (bomb_window && (bomb_.requested() || advice_requested_))))
            return;
        MsgWaitForMultipleObjectsEx(0, nullptr, reading ? INFINITE : static_cast<DWORD>(end - now), QS_ALLINPUT,
                                    MWMO_INPUTAVAILABLE);
    }
}

void TableWindow::animate_exchange() {
    screen_ = Screen::Trading;
    exchange_art_ = {};
    hover_ = pressed_ = {};
    exchange_phase_ = 0;
    redraw();
    auto last_tick = GetTickCount64();
    while (exchange_phase_ < 3.f || overlay_ != Action::None) {
        const bool running = overlay_ == Action::None;
        const float wave_ms = speed_ == TableSpeed::Slow ? 2400.f : speed_ == TableSpeed::Fast ? 520.f : 1300.f;
        MsgWaitForMultipleObjectsEx(0, nullptr, running ? 16 : INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        const auto now = GetTickCount64();
        if (running)
            exchange_phase_ = std::min(3.f, exchange_phase_ + static_cast<float>(now - last_tick) / wave_ms);
        last_tick = now;
        pump_messages();
        if (overlay_ == Action::None) redraw();
    }
    screen_ = Screen::Watching;
    exchange_art_ = {};
}

void TableWindow::announce_call(PlayerID caller, bool grand) {
    if (sound_) play_call_sound(grand);
    announcement_ = CallAnnouncement{caller, grand};
    announcement_art_ = {};
    const float base_ms = grand ? 2600.f : 2000.f;
    auto last_tick = GetTickCount64();
    while (announcement_->phase < 1.f || overlay_ != Action::None) {
        const bool running = overlay_ == Action::None;
        const float duration = speed_ == TableSpeed::Slow ? 1.6f * base_ms : speed_ == TableSpeed::Fast ? .6f * base_ms
                                                                                                         : base_ms;
        if (running) redraw();
        MsgWaitForMultipleObjectsEx(0, nullptr, running ? 16 : INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        const auto now = GetTickCount64();
        if (running)
            announcement_->phase = std::min(1.f, announcement_->phase + static_cast<float>(now - last_tick) / duration);
        last_tick = now;
        pump_messages();
    }
    announcement_.reset();
    announcement_art_ = {};
    redraw();
}

bool TableWindow::bomb_available() const {
    if (!view_ || !bomb_.holds_bomb() || waiting_for_exchange_) return false;
    if (screen_ == Screen::Turn && legal_)
        return std::any_of(legal_->begin(), legal_->end(), [](const MoveInfo& m) { return m.type == Bomb; });
    if (screen_ != Screen::Watching) return false;
    const auto counts = view_->get_cards_in_hands();
    if ((!counts[1] && !counts[3]) || !counts[0]) return false;
    return bomb_.available(view_->get_table_face());
}

bool TableWindow::can_suggest() const {
    if (!view_) return false;
    switch (screen_) {
    case Screen::Grand:
    case Screen::Peyman:
    case Screen::Exchange:
    case Screen::Wish:
    case Screen::Dragon:
        return true;
    case Screen::Turn:
    case Screen::Bomb:
        return legal_ && !legal_->empty();
    case Screen::Watching:
        return !waiting_for_exchange_ && (can_call_ || bomb_available());
    default:
        return false;
    }
}

void TableWindow::suggest() {
    assisted_ = true;
    const auto& advisor = bots_.strongest_available();
    toranj_ai::LookaheadPolicy policy(advisor.model.get(), toranj_ai::table_search());
    switch (screen_) {
    case Screen::Grand:
    case Screen::Peyman: {
        const bool call = policy.call_peyman(*view_, call_window_);
        suggestion_.button = {call ? Action::Accept : Action::Decline};
        suggestion_.text = call ? (screen_ == Screen::Grand ? L"Call Grand Peymān" : L"Call Peymān") : L"Skip the call";
        break;
    }
    case Screen::Exchange:
        exchange_ = policy.choose_exchange(*view_);
        selected_ = exchange_[0] | exchange_[1] | exchange_[2];
        suggestion_ = {{Action::Accept}, L"Give the three cards shown to their recipients"};
        break;
    case Screen::Turn:
    case Screen::Bomb:
        suggest_play(policy, !advisor.model);
        break;
    case Screen::Wish: {
        const auto rank = policy.choose_wish(*view_);
        suggestion_ = rank ? Suggestion{{Action::Rank, static_cast<int>(*rank)}, L"Wish for " + rank_name(static_cast<int>(*rank))}
                           : Suggestion{{Action::Decline}, L"Skip the wish"};
        break;
    }
    case Screen::Dragon: {
        const PlayerID recipient = policy.choose_dragon_recipient(*view_);
        suggestion_ = {{Action::Opponent, recipient}, L"Give the " + card_name(Cards::Dragon) + L" trick to " + seat_name(recipient)};
        break;
    }
    default:
        break;
    }
}

void TableWindow::suggest_play(toranj_ai::ScoringPolicy& policy, bool classic) {
    const auto& legal = *legal_;
    std::size_t choice;
    if (classic) {
        // The controllerless Classic seat takes the last legal play before the optional pass.
        choice = legal.size() - 1;
        if (choice && !legal[choice].cards) --choice;
    } else {
        choice = policy.choose_move(*view_, legal, move_window_, can_call_);
    }
    const auto& move = legal[choice];
    const bool bomb_picker = screen_ == Screen::Bomb;
    const bool selectable = move.cards && (!bomb_picker || move.type == Bomb);
    selected_ = selectable ? move.cards & CARD_BITS_MASK : 0;
    match_selection();
    if (selectable) {
        const auto it = std::find_if(matches_.begin(), matches_.end(),
                                     [&](std::size_t i) { return same_play(legal[i], move); });
        if (it != matches_.end()) variant_ = static_cast<std::size_t>(it - matches_.begin());
    }
    suggestion_.button = {selectable ? Action::Accept : Action::Decline};
    suggestion_.text = move_window_ == MoveOpportunity::Bomb && !move.cards
                           ? L"Skip the bomb" : describe(move, &view_->get_table_face());
    if (can_call_) {
        pending_call_ = policy.call_peyman(*view_, CallWindow::BeforeAction);
        suggestion_.text += pending_call_ ? L"  ·  Call Peymān" : L"  ·  Skip Peymān";
    }
    if (bomb_picker && move_window_ == MoveOpportunity::Turn && !selectable)
        suggestion_.text += L"  ·  Return with Cancel";
}

void TableWindow::match_selection() {
    matches_.clear();
    variant_ = 0;
    if (!legal_ || !selected_)
        return;
    for (std::size_t i = 0; i < legal_->size(); ++i) {
        const auto& move = (*legal_)[i];
        if ((screen_ == Screen::Bomb && move.type != Bomb) || (move.cards & CARD_BITS_MASK) != selected_)
            continue;
        const auto duplicate = [&](std::size_t index) { return same_play(move, (*legal_)[index]); };
        if (std::none_of(matches_.begin(), matches_.end(), duplicate))
            matches_.push_back(i);
    }
}

void TableWindow::select_card(int index) {
    const CardStack bit = cardBit(static_cast<unsigned>(index));
    if (screen_ != Screen::Exchange) {
        selected_ ^= bit;
        match_selection();
        return;
    }
    const auto prior = std::find(exchange_.begin(), exchange_.end(), bit);
    if (prior != exchange_.end()) {
        slot_ = static_cast<int>(prior - exchange_.begin());
        *prior = 0;
    } else {
        exchange_[slot_] = bit;
        for (int n = 1; n <= 3; ++n) {
            const int next = (slot_ + n) % 3;
            if (!exchange_[next]) {
                slot_ = next;
                break;
            }
        }
    }
    selected_ = exchange_[0] | exchange_[1] | exchange_[2];
}

void TableWindow::activate(Target target) {
    switch (target.action) {
    case Action::None:
        return;
    case Action::Help:
    case Action::AcePoems:
        overlay_ = overlay_ == target.action ? Action::None : target.action;
        hover_ = {};
        redraw();
        return;
    case Action::Sound:
        sound_ = !sound_;
        break;
    case Action::Speed:
        switch (speed_) {
        case TableSpeed::Normal: speed_ = TableSpeed::Slow; break;
        case TableSpeed::Slow:   speed_ = TableSpeed::Fast; break;
        case TableSpeed::Fast:   speed_ = TableSpeed::Normal; break;
        }
        break;
    case Action::Limit:
        limit_ = target.value;
        break;
    case Action::BotMenu:
        if (!bot_menu_) {
            try {
                bots_.refresh();
            } catch (const std::exception& e) {
                MessageBoxA(window_, e.what(), "Could not refresh bots", MB_OK | MB_ICONERROR);
                return;
            }
            const auto& selected = bots_.get(bot_id_);
            bot_page_ = static_cast<int>(&selected - bots_.options().data()) / bots_per_page;
        }
        bot_menu_ = !bot_menu_;
        break;
    case Action::BotPage:
        bot_page_ = target.value;
        break;
    case Action::BotMode:
        bot_id_ = target.value;
        bot_menu_ = false;
        break;
    case Action::Card:
        suggestion_ = {};
        select_card(target.value);
        break;
    case Action::Slot:
        slot_ = target.value;
        break;
    case Action::Clear:
        if ((screen_ == Screen::Turn || screen_ == Screen::Bomb) && suggestion_.button.action != Action::None)
            pending_call_ = false;
        suggestion_ = {};
        exchange_ = {};
        slot_ = 0;
        selected_ = 0;
        match_selection();
        break;
    case Action::Call:
        suggestion_ = {};
        advice_requested_ = false;
        pending_call_ = !pending_call_;
        break;
    case Action::RequestBomb:
        if (!bomb_available()) return;
        advice_requested_ = false;
        bomb_.toggle();
        if (screen_ == Screen::Turn) answer_ = -2;
        break;
    case Action::Variant:
        suggestion_ = {};
        variant_ = (variant_ + 1) % matches_.size();
        break;
    case Action::Suggest:
        if (!can_suggest()) return;
        if (screen_ == Screen::Watching)
            advice_requested_ = !advice_requested_;
        else if (suggestion_.button.action == Action::None)
            suggest();
        break;
    case Action::Decline:
        if (screen_ == Screen::Bomb) {
            advice_requested_ = move_window_ == MoveOpportunity::Turn && suggestion_.button.action == Action::Decline;
            answer_ = -1;
        } else {
            answer_ = screen_ == Screen::Turn ? pass_index_ : 0;
        }
        break;
    case Action::Accept:
        answer_ = (screen_ == Screen::Turn || screen_ == Screen::Bomb)
                      ? static_cast<int>(matches_.at(variant_))
                      : 1;
        break;
    case Action::Opponent:
    case Action::Rank:
        answer_ = target.value;
        break;
    }
    hover_ = {};
    if (!answer_ || target.action == Action::Speed)
        redraw();
}

int TableWindow::pick_move(const std::vector<MoveInfo>& choices, Screen screen, MoveOpportunity window,
                            CardStack initial) {
    legal_ = &choices;
    move_window_ = window;
    pass_index_ = choices.back().cards ? -1 : static_cast<int>(choices.size() - 1);
    selected_ = initial & CARD_BITS_MASK;
    const int choice = ask(screen);
    legal_ = nullptr;
    selected_ = 0;
    matches_.clear();
    return choice;
}

std::size_t TableWindow::choose_move(const GameKnowlege&, const std::vector<MoveInfo>& legal,
                                     MoveOpportunity window, bool can_call_peyman) {
    can_call_ = can_call_peyman;
    for (;;) {
        const auto indices = bomb_.take_request(legal);
        if (indices.size() == 1 && !advice_requested_) return indices.front();
        if (!indices.empty() || (window == MoveOpportunity::Bomb && advice_requested_)) {
            // Keep the engine's original indices and opportunity, even when only bombs are selectable.
            const auto first = indices.empty() ? 0 : indices.front();
            const int choice = pick_move(legal, Screen::Bomb, window, legal[first].cards);
            if (choice >= 0) return static_cast<std::size_t>(choice);
        }
        if (window == MoveOpportunity::Bomb) return legal.size() - 1;
        const int choice = pick_move(legal, Screen::Turn, window);
        if (choice >= 0) return static_cast<std::size_t>(choice);
    }
}

std::array<CardStack, 3> TableWindow::choose_exchange(const GameKnowlege&) {
    exchange_ = {};
    selected_ = 0;
    slot_ = 0;
    ask(Screen::Exchange);
    selected_ = 0;
    return exchange_;
}

bool TableWindow::call_peyman(const GameKnowlege&, CallWindow window) {
    if (window == CallWindow::BeforeAction && !advice_requested_)
        return std::exchange(pending_call_, false);
    call_window_ = window;
    pending_call_ = false;
    return ask(window == CallWindow::FirstEight ? Screen::Grand : Screen::Peyman) != 0;
}

std::optional<CardType> TableWindow::choose_wish(const GameKnowlege&) {
    const int rank = ask(Screen::Wish);
    return rank ? std::optional<CardType>(static_cast<CardType>(rank)) : std::nullopt;
}

PlayerID TableWindow::choose_dragon_recipient(const GameKnowlege&) { return ask(Screen::Dragon); }

void TableWindow::add_entry(std::wstring actor, std::wstring detail) {
    entries_.push_front({std::move(actor), std::move(detail)});
    if (entries_.size() > 6)
        entries_.pop_back();
}

void TableWindow::on_event(const GameKnowlege& view, const GameEvent& event) {
    unsigned delay = 0;
    bool reaction = false;
    bool announcement = false;
    const auto* peyman = std::get_if<PeymanCalled>(&event);
    const auto* grand = std::get_if<GrandPeymanCalled>(&event);
    if (std::holds_alternative<RoundStarted>(event)) {
        ++round_;
        entries_.clear();
        dog_play_.reset();
        exchange_ = {};
        received_ = {};
        pending_call_ = false;
        advice_requested_ = false;
        assisted_ = false;
        can_call_ = true;
        waiting_for_exchange_ = true;
        bomb_.set_hand(0);
    } else if (const auto* move = std::get_if<CardsMoved>(&event)) {
        if (move->reason == CardMoveReason::Exchange) {
            if (move->from == Locations::P0Hand)
                exchange_[3 - static_cast<int>(move->to)] = move->move.cards;
            else if (move->to == Locations::P0Hand)
                received_[3 - move->player] = move->move.cards;
        }
        if (is_card_play(move->reason)) {
            if (move->player == 0) {
                can_call_ = false;
                bomb_.played(move->move.cards);
            }
            const bool dog = move->move.cards == cardBit(Cards::Dog);
            if (dog) {
                dog_play_ = DogPlay{move->player, std::nullopt};
                announcement = true;
            } else if (dog_play_) {
                dog_play_->awaiting_play = false;
            }
            add_entry(seat_name(move->player), dog ? L"Played " + card_name(Cards::Dog) : describe(move->move));
            delay = dog ? 1000 : 600;
            const bool available = bomb_available();
            reaction = view.get_table_face().length && available;
            if (!available) bomb_.cancel();
        } else if (move->reason == CardMoveReason::TrickCollection) {
            bomb_.cancel();
            const int recipient = move->to - Locations::P0Bank;
            add_entry(seat_name(recipient), L"Took the trick");
            delay = 360;
        }
    } else if (const auto* pass = std::get_if<Passed>(&event)) {
        add_entry(seat_name(pass->player), L"Passed");
        delay = 240;
        reaction = bomb_available();
    } else if (peyman || grand) {
        const PlayerID caller = grand ? grand->player : peyman->player;
        if (caller == 0)
            can_call_ = false;
        add_entry(seat_name(caller), grand ? L"Called Grand Peymān" : L"Called Peymān");
        announce_call(caller, grand != nullptr);
    } else if (const auto* wish = std::get_if<WishChosen>(&event)) {
        add_entry(seat_name(wish->player), L"Wished for " + rank_name(static_cast<int>(wish->rank)));
        delay = 350;
    } else if (const auto* turn = std::get_if<TurnChanged>(&event)) {
        if (waiting_for_exchange_) {
            animate_exchange();
            waiting_for_exchange_ = false;
            bomb_.set_hand(view.get_cards_in_Location(P0Hand));
            add_entry(seat_name(turn->player), L"Opening lead (" + card_name(Cards::Mahjong) + L" holder)");
            if (turn->player != 0)
                delay = 600;
        } else if (dog_play_ && !dog_play_->lead) {
            dog_play_->lead = turn->player;
        }
    } else if (const auto* score = std::get_if<RoundScored>(&event)) {
        advice_requested_ = false;
        round_points_ = score->points;
        round_change_ = 0;
        if (!rated_bots_) {
            round_rating_ = RoundRating::UnratedBots;
        } else if (assisted_) {
            round_rating_ = RoundRating::Assisted;
        } else {
            round_rating_ = RoundRating::Rated;
            round_change_ = rating_.update(*rated_bots_, score->points[0] - score->points[1]);
            match_change_ += round_change_;
            save_rating(rating_file_, rating_);
        }
        const auto totals = view.get_standings();
        if (std::max(totals[0], totals[1]) < limit_ || totals[0] == totals[1])
            ask(Screen::RoundEnd);
    }
    if (advice_requested_ && !can_suggest()) advice_requested_ = false;
    if (delay) {
        if (speed_ != TableSpeed::Fast || reaction || announcement)
            redraw();
        pace(delay, reaction);
    }
}
} // namespace table
