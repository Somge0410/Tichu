#pragma once

#include <array>

namespace table {
struct AcePoem {
    const wchar_t* suit;
    int ghazal;
    // Each printed line ends at a phrase boundary in the first hemistich.
    const wchar_t* inscription;
    const wchar_t* second_hemistich;
    std::array<const wchar_t*, 2> english;
};

// In deck color order. Ghazal numbers follow Ganjoor's edition of the Divan of Hafez.
inline constexpr std::array<AcePoem, 4> ace_poems{{
    {L"Blue Ace", 164, L"نفسِ بادِ صبا\nمُشک‌فشان خواهد شد",
     L"عالَمِ پیر دگرباره جوان خواهد شد",
     {L"The dawn breeze will scatter musk.", L"This old world will grow young again."}},
    {L"Green Ace", 115, L"درختِ دوستی بنشان\nکه کامِ دل به بار آرد",
     L"نهالِ دشمنی بَرکَن که رنج بی‌شمار آرد",
     {L"Plant the tree of friendship to reap your heart’s desire.",
      L"Uproot the sapling of enmity, whose sorrows have no end."}},
    {L"Red Ace", 130, L"سحر بلبل\nحکایت با صبا کرد",
     L"که عشقِ رویِ گل با ما چه‌ها کرد",
     {L"At dawn the nightingale told the breeze", L"what love of the rose’s face had done to us."}},
    {L"Black Ace", 65, L"هر وقتِ خوش\nکه دست دهد،\nمغتنم شمار",
     L"کس را وقوف نیست که انجامِ کار چیست",
     {L"Treasure each happy moment as it comes.", L"No one knows how the story ends."}},
}};
} // namespace table
