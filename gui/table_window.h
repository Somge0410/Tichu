#pragma once

#include "player_controller.h"
#include "bot_catalog.h"
#include "bomb_control.h"
#include "player_rating.h"

#include <windows.h>
#include <array>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <tuple>

namespace Gdiplus {
class Image;
class Bitmap;
}
namespace table {
enum class TableSpeed { Normal, Slow, Fast };
enum class Screen {
    Lobby,
    Watching,
    Grand,
    Peyman,
    Exchange,
    Trading,
    Turn,
    Bomb,
    Wish,
    Dragon,
    RoundEnd,
    MatchEnd
};
enum class Action {
    None,
    Speed,
    Sound,
    Help,
    AcePoems,
    Limit,
    BotMenu,
    BotPage,
    BotMode,
    Accept,
    Decline,
    Card,
    Slot,
    Suggest,
    Clear,
    Variant,
    Call,
    RequestBomb,
    Rank,
    Opponent
};

struct Target {
    Action action = Action::None;
    int value = 0;
    bool operator==(Target other) const { return action == other.action && value == other.value; }
};
struct Hit {
    float x, y, w, h;
    Target target;
};
struct Entry {
    std::wstring actor, detail;
};

std::wstring seat_name(PlayerID seat);
std::wstring rank_name(int rank);
struct SpecialCardLabel {
    const wchar_t* name;
    const wchar_t* persian;
    const wchar_t* corner;
};
const SpecialCardLabel& special_card_label(Cards card);
std::wstring card_name(Cards card);
std::wstring describe(const MoveInfo& move, const MoveInfo* preceding = nullptr);

using SuitImages = std::array<std::unique_ptr<Gdiplus::Image>, 4>;

class TableWindow final : public PlayerController {
public:
    explicit TableWindow(BotCatalog& bots);
    ~TableWindow() override;
    void run(HINSTANCE instance, int show);

private:
    friend class TablePainter;
    void on_event(const GameKnowlege& view, const GameEvent& event) override;
    std::size_t choose_move(const GameKnowlege&, const std::vector<MoveInfo>& legal, MoveOpportunity window,
                            bool can_call_peyman) override;
    std::array<CardStack, 3> choose_exchange(const GameKnowlege&) override;
    bool call_peyman(const GameKnowlege&, CallWindow window) override;
    std::optional<CardType> choose_wish(const GameKnowlege&) override;
    PlayerID choose_dragon_recipient(const GameKnowlege&) override;

    static LRESULT CALLBACK window_proc(HWND, UINT, WPARAM, LPARAM);
    void load_artwork(HINSTANCE instance);
    void paint(HDC dc);
    void redraw();
    Target hit_test(int x, int y) const;
    void activate(Target target);
    int ask(Screen screen);
    void pump_messages();
    void pace(unsigned milliseconds, bool bomb_window);
    void animate_exchange();
    void announce_call(PlayerID caller, bool grand);
    bool bomb_available() const;
    bool can_suggest() const;
    void suggest();
    void suggest_play(toranj_ai::ScoringPolicy& policy, bool classic);
    int pick_move(const std::vector<MoveInfo>& choices, Screen screen, MoveOpportunity window,
                  CardStack initial = 0);
    void select_card(int index);
    void match_selection();
    void add_entry(std::wstring actor, std::wstring detail);

    HWND window_ = nullptr;
    std::unique_ptr<Gdiplus::Image> dragon_;
    std::array<SuitImages, 3> court_;
    std::unique_ptr<Gdiplus::Image> simurgh_;
    std::unique_ptr<Gdiplus::Image> saluki_, cypress_, carpet_;
    std::array<std::unique_ptr<Gdiplus::Image>, 3> seat_emblems_;
    std::unique_ptr<Gdiplus::Image> card_paper_, floral_divider_;
    SuitImages suit_papers_;
    const GameKnowlege* view_ = nullptr;
    const std::vector<MoveInfo>* legal_ = nullptr;
    Screen screen_ = Screen::Lobby;
    BotCatalog& bots_;
    int bot_id_, bot_page_ = 0;
    bool bot_menu_ = false;
    static constexpr int bots_per_page = 6;
    Action overlay_ = Action::None;
    TableSpeed speed_ = TableSpeed::Normal;
    bool sound_ = true;
    bool closed_ = false;
    bool can_call_ = false, pending_call_ = false, waiting_for_exchange_ = false;
    BombControl bomb_;
    struct DogPlay {
        PlayerID player;
        std::optional<PlayerID> lead;
        bool awaiting_play = true;
    };
    std::optional<DogPlay> dog_play_;
    int limit_ = 500, round_ = 0;
    std::optional<int> answer_;
    struct Suggestion {
        Target button;
        std::wstring text;
    } suggestion_;
    bool advice_requested_ = false;
    MoveOpportunity move_window_ = MoveOpportunity::Turn;
    CallWindow call_window_ = CallWindow::BeforeExchange;
    CardStack selected_ = 0;
    std::vector<std::size_t> matches_;
    std::size_t variant_ = 0;
    int pass_index_ = -1, slot_ = 0;
    std::array<CardStack, 3> exchange_{}, received_{};
    float exchange_phase_ = 0;
    struct ExchangeArtwork {
        std::unique_ptr<Gdiplus::Bitmap> backdrop;
        std::array<std::unique_ptr<Gdiplus::Bitmap>, static_cast<int>(Cards::Count)> faces;
        CardStack hand = 0;
        Target hover;
        TableSpeed speed = TableSpeed::Normal;
        int slot = -1;
    } exchange_art_;
    // A Peymān pledge plays out over the table while the round waits.
    struct CallAnnouncement {
        PlayerID caller;
        bool grand;
        float phase = 0;
    };
    std::optional<CallAnnouncement> announcement_;
    struct AnnouncementArtwork {
        std::unique_ptr<Gdiplus::Bitmap> backdrop;
        Target hover;
    } announcement_art_;
    std::deque<Entry> entries_;
    Standings round_points_{};
    // Your rating learns from rounds against rated bots in which you played without advice.
    enum class RoundRating { Rated, Assisted, UnratedBots };
    PlayerRating rating_;
    std::filesystem::path rating_file_;
    std::optional<double> rated_bots_;
    RoundRating round_rating_ = RoundRating::Rated;
    bool assisted_ = false;
    double round_change_ = 0, match_change_ = 0;
    float scale_ = 1, origin_y_ = 0;
    std::vector<Hit> hits_;
    Target hover_{}, pressed_{};
    // Card faces and the carpet are painted once at display resolution and copied afterwards, so a click
    // repaints in milliseconds. Faces are keyed by card, device size, Simurgh value and selection.
    std::map<std::tuple<int, int, int, int, bool>, std::unique_ptr<Gdiplus::Bitmap>> face_cache_;
    std::unique_ptr<Gdiplus::Bitmap> carpet_art_;
    // The window's back buffer: a device-independent bitmap reused between paints and copied in one transfer.
    struct Frame {
        HBITMAP dib = nullptr;
        int width = 0, height = 0;
        std::unique_ptr<Gdiplus::Bitmap> canvas;
    } frame_;
};
} // namespace table
