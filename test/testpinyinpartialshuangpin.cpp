/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <fcitx-utils/log.h>
#include <fcitx-utils/utf8.h>
#include "libime/core/historybigram.h"
#include "libime/core/lattice.h"
#include "libime/core/userlanguagemodel.h"
#include "libime/pinyin/constants.h"
#include "libime/pinyin/pinyincontext.h"
#include "libime/pinyin/pinyincorrectionprofile.h"
#include "libime/pinyin/pinyindecoder.h"
#include "libime/pinyin/pinyindecoder_p.h"
#include "libime/pinyin/pinyindictionary.h"
#include "libime/pinyin/pinyinencoder.h"
#include "libime/pinyin/pinyinime.h"
#include "libime/pinyin/shuangpinprofile.h"
#include "testdir.h"

using namespace libime;

namespace {
std::unique_ptr<PinyinIME> makeIME() {
    auto ime =
        std::make_unique<PinyinIME>(std::make_unique<PinyinDictionary>(),
                                    std::make_unique<UserLanguageModel>());
    ime->setShuangpinProfile(
        std::make_shared<ShuangpinProfile>(ShuangpinBuiltinProfile::Xiaohe));
    ime->setFuzzyFlags(PinyinFuzzyFlag::PartialSp);
    ime->setPartialSpLength(3);
    ime->setNBest(2);
    // Exact wu+m wins by score; the highest abbreviation is 为什么.
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wu'ming", "无名", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wu'mi", "五米", -0.2F);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wei'shen'me", "为什么",
                         -1);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wan'shen'me", "玩什么",
                         -2);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wan'quan", "完全", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "ni'hao", "你好", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "nang", "囊", 0);
    return ime;
}

void expectFirst(PinyinContext &c, const std::string &word) {
    FCITX_ASSERT(!c.candidates().empty());
    FCITX_ASSERT(c.candidates().front().toString() == word)
        << c.candidates().front().toString() << " expected " << word;
    std::unordered_set<std::string> identities;
    std::unordered_set<std::string> texts;
    for (const auto &candidate : c.candidates()) {
        const auto text = candidate.toString();
        const auto identity = text + "|" + c.candidateFullPinyin(candidate) + "|" +
            std::to_string(candidate.sentence().back()->to()->index());
        FCITX_ASSERT(identities.insert(identity).second);
        texts.insert(text);
    }
    FCITX_ASSERT(texts.size() == c.candidateSet().size());
}

void expectBestAbbreviation(PinyinContext &c, const std::string &word) {
    const auto &candidates = c.candidates();
    const auto best = std::ranges::find_if(candidates, [&c](const auto &item) {
        return c.isBestShuangpinAbbreviation(item);
    });
    FCITX_ASSERT(best != candidates.end()) << word;
    FCITX_ASSERT(best->toString() == word) << best->toString() << " expected " << word;
    FCITX_ASSERT(std::ranges::count_if(candidates, [&c](const auto &item) {
        return c.isBestShuangpinAbbreviation(item);
    }) == 1);
    for (const auto &candidate : candidates) {
        if (c.isShuangpinAbbreviation(candidate)) {
            FCITX_ASSERT(candidate.score() <= best->score());
        }
    }
}

void choose(PinyinContext &c, const std::string &word, bool learn = true) {
    const auto it =
        std::ranges::find(c.candidates(), word, &SentenceResult::toString);
    FCITX_ASSERT(it != c.candidates().end()) << word;
    c.select(std::distance(c.candidates().begin(), it));
    FCITX_ASSERT(c.selected());
    if (learn) {
        c.learn();
    }
    c.clear();
}

size_t partialLongWordCompletionCount(const PinyinContext &context) {
    return std::ranges::count_if(
        context.candidates(), [](const auto &candidate) {
            return std::ranges::any_of(
                candidate.sentence(), [](const auto *node) {
                    return node->template as<PinyinLatticeNode>()
                        .isPartialLongWordCompletion();
                });
        });
}

void testPartialLongWordCandidateLimit() {
    auto ime = makeIME();
    ime->setPartialLongWordLimit(3);
    ime->setWordCandidateLimit(0);
    FCITX_ASSERT(ime->partialLongWordCandidateLimit() == 7);
    ime->setPartialLongWordCandidateLimit(2);
    for (const auto &[suffix, word] :
         {std::pair{"ne", "为什么呢"}, std::pair{"ba", "为什么吧"},
          std::pair{"le", "为什么了"}, std::pair{"ma", "为什么吗"},
          std::pair{"ni", "为什么你"}, std::pair{"a", "为什么啊"},
          std::pair{"de", "为什么的"}, std::pair{"guo", "为什么过"}}) {
        ime->dict()->addWord(PinyinDictionary::SystemDict,
                             std::string("wei'shen'me'") + suffix, word, 0);
    }

    PinyinContext context(ime.get());
    context.setUseShuangpin(true);
    context.type("wum");
    FCITX_ASSERT(partialLongWordCompletionCount(context) == 2);
    FCITX_ASSERT(context.candidateSet().contains("无名"));
    FCITX_ASSERT(context.candidateSet().contains("为什么"));

    ime->setPartialLongWordCandidateLimit(0);
    context.clear();
    context.type("wum");
    FCITX_ASSERT(partialLongWordCompletionCount(context) == 0);
    FCITX_ASSERT(context.candidateSet().contains("无名"));
}

void testPromotionAndLearning() {
    auto ime = makeIME();
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    c.type("wum");
    expectBestAbbreviation(c, "为什么");
    FCITX_ASSERT(c.candidateSet().contains("玩什么"));
    expectFirst(c, "无名");
    // Cancelled selections do not add learning; score order is unchanged.
    choose(c, "无名", false);
    c.type("wum");
    choose(c, "无名", false);
    c.type("wum");
    expectBestAbbreviation(c, "为什么");

    choose(c, "无名");
    c.type("wum");
    expectBestAbbreviation(c, "为什么");
    choose(c, "无名");
    c.type("wum");
    expectFirst(c, "无名");
    FCITX_ASSERT(c.candidateSet().contains("为什么"));

    // Existing history persistence and forgetting carry the preference.
    std::stringstream history;
    ime->model()->save(history);
    auto restored = makeIME();
    restored->model()->load(history);
    PinyinContext afterRestart(restored.get());
    afterRestart.setUseShuangpin(true);
    afterRestart.type("wum");
    expectFirst(afterRestart, "无名");
    restored->model()->history().forget("无名");
    afterRestart.clear();
    afterRestart.type("wum");
    expectBestAbbreviation(afterRestart, "为什么");
}

void testThresholdAndModes() {
    auto ime = makeIME();
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    ime->setPartialSpLength(4);
    c.type("wum");
    FCITX_ASSERT(!c.candidateSet().contains("为什么"));
    ime->setPartialSpLength(3);
    FCITX_ASSERT(c.empty());
    c.type("wum");
    expectBestAbbreviation(c, "为什么");
    ime->setPartialSpLength(2);
    c.type("wq");
    FCITX_ASSERT(c.candidateSet().contains("完全"));
    c.clear();
    c.type("nh");
    FCITX_ASSERT(c.candidateSet().contains("你好"));
    expectFirst(c, "囊");
    ime->setFuzzyFlags(PinyinFuzzyFlag::None);
    c.type("wum");
    FCITX_ASSERT(!c.candidateSet().contains("为什么"));
    c.clear();
    c.setUseShuangpin(false);
    ime->setFuzzyFlags(PinyinFuzzyFlag::PartialSp);
    c.type("wuming");
    expectFirst(c, "无名");
}

void testBounds() {
    auto ime = makeIME();
    ime->setPartialSpLength(0);
    FCITX_ASSERT(ime->partialSpLength() == 0);
    ime->setPartialSpLength(1);
    FCITX_ASSERT(ime->partialSpLength() == 2);
    ime->setPartialSpLength(2);
    FCITX_ASSERT(ime->partialSpLength() == 2);
    ime->setPartialSpLength(100);
    FCITX_ASSERT(ime->partialSpLength() == 4);
}

void testCandidateLimitAndExplicitBoundaries() {
    auto ime = makeIME();
    ime->setNBest(1);
    ime->setWordCandidateLimit(1);
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    c.type("wum");
    expectBestAbbreviation(c, "为什么");
    FCITX_ASSERT(c.candidates().size() == 1);
    FCITX_ASSERT(c.isBestShuangpinAbbreviation(c.candidates().front()));

    // Explicit syllable boundaries keep wu+m and its ordinary ranking.
    ime->setWordCandidateLimit(0);
    c.clear();
    c.type("wum");
    FCITX_ASSERT(c.selectSyllable(
        0, 2, PinyinSyllable(PinyinInitial::W, PinyinFinal::U)));
    expectFirst(c, "无名");
    FCITX_ASSERT(!c.candidateSet().contains("为什么"));
    c.clear();
    c.type("wu'm");
    expectFirst(c, "无名");

    // A long-word completion cannot masquerade as a bare abbreviation.
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wei'shen'me'ne",
                         "为什么呢", 3);
    ime->setPartialLongWordLimit(3);
    c.clear();
    c.type("wum");
    expectBestAbbreviation(c, "为什么");
    FCITX_ASSERT(c.candidateSet().contains("为什么呢"));
}

void testAutomaticInitialFuzzy() {
    const ShuangpinProfile profile(ShuangpinBuiltinProfile::Xiaohe);
    for (const auto &[key, initial, alternate, fuzzy] :
         {std::tuple{'z', PinyinInitial::Z, PinyinInitial::ZH,
                     PinyinFuzzyFlag::Z_ZH},
          std::tuple{'v', PinyinInitial::ZH, PinyinInitial::Z,
                     PinyinFuzzyFlag::Z_ZH},
          std::tuple{'c', PinyinInitial::C, PinyinInitial::CH,
                     PinyinFuzzyFlag::C_CH},
          std::tuple{'i', PinyinInitial::CH, PinyinInitial::C,
                     PinyinFuzzyFlag::C_CH},
          std::tuple{'s', PinyinInitial::S, PinyinInitial::SH,
                     PinyinFuzzyFlag::S_SH},
          std::tuple{'u', PinyinInitial::SH, PinyinInitial::S,
                     PinyinFuzzyFlag::S_SH}}) {
        const auto hasSyllable = [](const auto &syllables,
                                    PinyinInitial initial, PinyinFinal final,
                                    PinyinFuzzyFlags flags) {
            return std::ranges::any_of(syllables, [&](const auto &entry) {
                return entry.first == initial &&
                       std::ranges::any_of(entry.second,
                                           [&](const auto &value) {
                                               return value.first == final &&
                                                      value.second == flags;
                                           });
            });
        };
        const auto partial = PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
            std::string(1, key), profile, PinyinFuzzyFlag::None);
        FCITX_ASSERT(hasSyllable(partial, initial, PinyinFinal::Invalid,
                                 PinyinFuzzyFlag::None));
        FCITX_ASSERT(
            hasSyllable(partial, alternate, PinyinFinal::Invalid, fuzzy));
        const PinyinFuzzyFlags disabled =
            PinyinFuzzyFlag::DisableShuangpinInitialFuzzy;
        const auto exact = PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
            std::string(1, key), profile, disabled);
        FCITX_ASSERT(hasSyllable(exact, initial, PinyinFinal::Invalid,
                                 PinyinFuzzyFlag::None));
        FCITX_ASSERT(
            !hasSyllable(exact, alternate, PinyinFinal::Invalid, fuzzy));
        const auto explicitFuzzy =
            PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
                std::string(1, key), profile, disabled | fuzzy);
        FCITX_ASSERT(hasSyllable(explicitFuzzy, alternate,
                                 PinyinFinal::Invalid, fuzzy));

        // Valid two-key syllables still require the explicit fuzzy option.
        const auto full = PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
            std::string(1, key) + "a", profile, PinyinFuzzyFlag::None);
        FCITX_ASSERT(
            hasSyllable(full, initial, PinyinFinal::A, PinyinFuzzyFlag::None));
        FCITX_ASSERT(!hasSyllable(full, alternate, PinyinFinal::A, fuzzy));
        const auto enabled = PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
            std::string(1, key) + "a", profile, fuzzy);
        FCITX_ASSERT(hasSyllable(enabled, alternate, PinyinFinal::A, fuzzy));
        FCITX_ASSERT(
            PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
                std::string(1, key) + "a", profile, disabled) == full);
        FCITX_ASSERT(
            PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
                std::string(1, key) + "a", profile, disabled | fuzzy) ==
            enabled);

        const auto fullPinyinInitial =
            PinyinEncoder::stringToSyllablesWithFuzzyFlags(
                PinyinEncoder::initialToString(initial), nullptr,
                PinyinFuzzyFlag::None);
        FCITX_ASSERT(hasSyllable(fullPinyinInitial, initial,
                                 PinyinFinal::Invalid, PinyinFuzzyFlag::None));
        FCITX_ASSERT(hasSyllable(fullPinyinInitial, alternate,
                                 PinyinFinal::Invalid, fuzzy));
        FCITX_ASSERT(PinyinEncoder::stringToSyllablesWithFuzzyFlags(
                         PinyinEncoder::initialToString(initial), nullptr,
                         disabled) == fullPinyinInitial);
        const auto fullPinyinSyllable =
            PinyinEncoder::stringToSyllablesWithFuzzyFlags(
                PinyinEncoder::initialToString(initial) + "a", nullptr,
                PinyinFuzzyFlag::None);
        FCITX_ASSERT(hasSyllable(fullPinyinSyllable, initial, PinyinFinal::A,
                                 PinyinFuzzyFlag::None));
        FCITX_ASSERT(
            !hasSyllable(fullPinyinSyllable, alternate, PinyinFinal::A, fuzzy));
        FCITX_ASSERT(PinyinEncoder::stringToSyllablesWithFuzzyFlags(
                         PinyinEncoder::initialToString(initial) + "a",
                         nullptr, disabled) == fullPinyinSyllable);
    }

    // Exact aliases on a merged keyboard must retain their exact flags, even
    // when an automatic fuzzy version was generated first.
    const ShuangpinProfile merged(profile, {{'z', 'z'},
                                            {'v', 'z'},
                                            {'c', 'c'},
                                            {'i', 'c'},
                                            {'s', 's'},
                                            {'u', 's'}});
    for (const auto &[key, first, second] :
         {std::tuple{'z', PinyinInitial::Z, PinyinInitial::ZH},
          std::tuple{'c', PinyinInitial::C, PinyinInitial::CH},
          std::tuple{'s', PinyinInitial::S, PinyinInitial::SH}}) {
        const auto syllables =
            PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
                std::string(1, key), merged, PinyinFuzzyFlag::None);
        FCITX_ASSERT(
            PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
                std::string(1, key), merged,
                PinyinFuzzyFlag::DisableShuangpinInitialFuzzy) == syllables);
        for (const auto initial : {first, second}) {
            const auto it = std::ranges::find(
                syllables, initial, &decltype(syllables)::value_type::first);
            FCITX_ASSERT(it != syllables.end());
            FCITX_ASSERT(std::ranges::any_of(it->second, [](const auto &value) {
                return value.first == PinyinFinal::Invalid &&
                       value.second == PinyinFuzzyFlag::None;
            }));
        }
    }

    auto ime = makeIME();
    // Initial fuzzy matching follows the abbreviation switch and threshold,
    // including pairs that are not valid full shuangpin.
    ime->setFuzzyFlags(PinyinFuzzyFlag::PartialSp);
    ime->setPartialSpLength(2);
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "she'qu", "社区");
    ime->dict()->addWord(PinyinDictionary::SystemDict, "zheng'que", "正确");
    ime->dict()->addWord(PinyinDictionary::SystemDict, "chu'qu", "出去");
    for (const auto &[input, word] :
         {std::pair{"sq", "社区"}, std::pair{"zq", "正确"},
          std::pair{"cq", "出去"}}) {
        c.type(input);
        FCITX_ASSERT(c.candidateSet().contains(word)) << input;
        c.clear();
    }
    // Changing the option clears existing matches before decoding the same
    // input again, including dictionary match caches.
    c.type("sq");
    FCITX_ASSERT(c.candidateSet().contains("社区"));
    ime->setFuzzyFlags({PinyinFuzzyFlag::PartialSp,
                        PinyinFuzzyFlag::DisableShuangpinInitialFuzzy});
    FCITX_ASSERT(c.empty());
    for (const auto &[input, word] :
         {std::pair{"sq", "社区"}, std::pair{"zq", "正确"},
          std::pair{"cq", "出去"}}) {
        c.type(input);
        FCITX_ASSERT(!c.candidateSet().contains(word)) << input;
        c.clear();
    }
    for (const auto &[input, word] :
         {std::pair{"uq", "社区"}, std::pair{"vq", "正确"},
          std::pair{"iq", "出去"}}) {
        c.type(input);
        FCITX_ASSERT(c.candidateSet().contains(word)) << input;
        c.clear();
    }
    ime->setFuzzyFlags({PinyinFuzzyFlag::PartialSp,
                        PinyinFuzzyFlag::DisableShuangpinInitialFuzzy,
                        PinyinFuzzyFlag::S_SH});
    c.type("sq");
    FCITX_ASSERT(c.candidateSet().contains("社区"));
    ime->setFuzzyFlags(PinyinFuzzyFlag::PartialSp);
    FCITX_ASSERT(c.empty());
    c.type("sq");
    FCITX_ASSERT(c.candidateSet().contains("社区"));
    ime->setFuzzyFlags(PinyinFuzzyFlag::None);
    // Xiaohe ws is a valid pair, so wsm still needs the PartialSp graph.
    c.type("wsm");
    FCITX_ASSERT(!c.candidateSet().contains("为什么"));
    c.clear();
    c.type("wum");
    FCITX_ASSERT(!c.candidateSet().contains("为什么"));

    // Enabling shorter partial matching retains the best abbreviation.
    ime->setPartialSpLength(3);
    ime->setFuzzyFlags(PinyinFuzzyFlag::PartialSp);
    c.type("wsm");
    expectBestAbbreviation(c, "为什么");
    FCITX_ASSERT(c.candidateSet().contains("玩什么"));
    FCITX_ASSERT(!ime->fuzzyFlags().test(PinyinFuzzyFlag::S_SH));
    c.clear();
    c.type("wum");
    expectBestAbbreviation(c, "为什么");

    ime->setFuzzyFlags(PinyinFuzzyFlag::None);
    c.setUseShuangpin(false);
    c.type("wsm");
    FCITX_ASSERT(c.candidateSet().contains("为什么"));
    c.clear();
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wo'sao'miao", "我扫描");
    c.type("wshm");
    FCITX_ASSERT(c.candidateSet().contains("我扫描"));
    c.clear();
    ime->dict()->addWord(PinyinDictionary::SystemDict, "zi", "资");
    ime->dict()->addWord(PinyinDictionary::SystemDict, "zhi", "支");
    ime->setPartialSpLength(2);
    c.type("zh");
    FCITX_ASSERT(c.candidateSet().contains("资"));
    FCITX_ASSERT(c.candidateSet().contains("支"));
    c.clear();
    c.type("zhi");
    FCITX_ASSERT(c.candidateSet().contains("支"));
    FCITX_ASSERT(!c.candidateSet().contains("资"));
}
void testGroupedInitialMatching() {
    const ShuangpinProfile profile(ShuangpinBuiltinProfile::Xiaohe);
    FCITX_ASSERT(!profile.isGrouped());
    std::unordered_map<char, char> mapping;
    for (const std::string group :
         {"q", "we", "rt", "y", "u", "io", "p", "a", "sd", "fg", "h", "jk",
          "l;", "z", "xc", "v", "bn", "m"}) {
        for (char key : group) {
            mapping.emplace(key, group.front());
        }
    }
    const ShuangpinProfile grouped(profile, mapping);
    FCITX_ASSERT(grouped.isGrouped());
    FCITX_ASSERT(ShuangpinProfile(grouped).isGrouped());
    for (const auto &[key, exact, alternate, fuzzy] :
         {std::tuple{'z', PinyinInitial::Z, PinyinInitial::ZH,
                     PinyinFuzzyFlag::Z_ZH},
          std::tuple{'v', PinyinInitial::ZH, PinyinInitial::Z,
                     PinyinFuzzyFlag::Z_ZH},
          std::tuple{'c', PinyinInitial::C, PinyinInitial::CH,
                     PinyinFuzzyFlag::C_CH},
          std::tuple{'i', PinyinInitial::CH, PinyinInitial::C,
                     PinyinFuzzyFlag::C_CH},
          std::tuple{'s', PinyinInitial::S, PinyinInitial::SH,
                     PinyinFuzzyFlag::S_SH},
          std::tuple{'u', PinyinInitial::SH, PinyinInitial::S,
                     PinyinFuzzyFlag::S_SH}}) {
        const auto hasInitial = [](const auto &syllables,
                                   PinyinInitial initial) {
            return std::ranges::any_of(syllables, [&](const auto &entry) {
                return entry.first == initial &&
                       std::ranges::any_of(entry.second, [](const auto &value) {
                           return value.first == PinyinFinal::Invalid;
                       });
            });
        };
        const std::string input(1, mapping.at(key));
        const auto matches = PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
            input, grouped, PinyinFuzzyFlag::None);
        FCITX_ASSERT(hasInitial(matches, exact)) << key;
        FCITX_ASSERT(!hasInitial(matches, alternate)) << key;
        const auto explicitlyEnabled =
            PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(input, grouped,
                                                              fuzzy);
        FCITX_ASSERT(hasInitial(explicitlyEnabled, alternate)) << key;
    }

    auto ime = makeIME();
    ime->setShuangpinProfile(std::make_shared<ShuangpinProfile>(grouped));
    ime->dict()->addWord(PinyinDictionary::SystemDict, "nan'shi'zi'chuan'dui",
                         "南十字船队", 0);
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    // The physical keys bn/u/v/io/sd encode b/u/v/i/s. The third key is
    // zh, not z, even when all five keys are interpreted as initials.
    c.type("buvis");
    FCITX_ASSERT(!c.candidateSet().contains("南十字船队"));
    c.clear();
    c.type("buzis");
    FCITX_ASSERT(c.candidateSet().contains("南十字船队"));
}

void testContextCorrectionRestriction() {
    auto ime = makeIME();
    const auto correction = std::make_shared<PinyinCorrectionProfile>(
        BuiltinPinyinCorrectionProfile::Qwerty);
    ime->setCorrectionProfile(correction);
    ime->setShuangpinProfile(std::make_shared<ShuangpinProfile>(
        ShuangpinBuiltinProfile::Xiaohe, correction.get()));
    ime->setFuzzyFlags({PinyinFuzzyFlag::Correction, PinyinFuzzyFlag::S_SH});
    ime->dict()->addWord(PinyinDictionary::SystemDict, "ni", "你");

    PinyinContext ordinary(ime.get());
    PinyinContext compact(ime.get());
    ordinary.setUseShuangpin(true);
    compact.setUseShuangpin(true);
    compact.setCorrectionEnabled(false);
    ordinary.type("mi");
    compact.type("mi");
    FCITX_ASSERT(ordinary.candidateSet().contains("你"));
    FCITX_ASSERT(!compact.candidateSet().contains("你"));
    FCITX_ASSERT(!compact.selectSyllable(
        0, 2, PinyinSyllable(PinyinInitial::N, PinyinFinal::I)));
    FCITX_ASSERT(ime->fuzzyFlags().test(PinyinFuzzyFlag::Correction));
    FCITX_ASSERT(compact.fuzzyFlags().test(PinyinFuzzyFlag::S_SH));

    // Restriction changes invalidate graph/match caches and retain typed keys.
    compact.setCorrectionEnabled(true);
    FCITX_ASSERT(compact.userInput() == "mi");
    FCITX_ASSERT(compact.candidateSet().contains("你"));
    compact.setCorrectionEnabled(false);
    FCITX_ASSERT(compact.userInput() == "mi");
    FCITX_ASSERT(!compact.candidateSet().contains("你"));
    FCITX_ASSERT(ordinary.candidateSet().contains("你"));

    // Reapplying the shared config cannot reactivate restricted correction.
    ime->setFuzzyFlags({PinyinFuzzyFlag::Correction, PinyinFuzzyFlag::S_SH});
    ordinary.type("mi");
    compact.type("mi");
    FCITX_ASSERT(ordinary.candidateSet().contains("你"));
    FCITX_ASSERT(!compact.candidateSet().contains("你"));

    ordinary.clear();
    compact.clear();
    ordinary.setUseShuangpin(false);
    compact.setUseShuangpin(false);
    ordinary.type("mi");
    compact.type("mi");
    FCITX_ASSERT(ordinary.candidateSet().contains("你"));
    FCITX_ASSERT(!compact.candidateSet().contains("你"));
    compact.clear();
    compact.type("ni");
    FCITX_ASSERT(compact.candidateSet().contains("你"));

    // Returning to a permitted layout respects a disabled saved option.
    ime->setFuzzyFlags(PinyinFuzzyFlag::S_SH);
    compact.setCorrectionEnabled(true);
    compact.type("mi");
    FCITX_ASSERT(!compact.candidateSet().contains("你"));
}
void testAbbreviationThresholds() {
    for (const bool shuangpin : {false, true}) {
        auto ime = makeIME();
        ime->dict()->addWord(PinyinDictionary::SystemDict, "ni", "你", 0);
        ime->dict()->addWord(PinyinDictionary::SystemDict, "hao", "好", 0);
        ime->dict()->addWord(PinyinDictionary::SystemDict, "ni'hao'ma", "你好吗", 0);
        ime->dict()->addWord(PinyinDictionary::SystemDict, "ni'hao'ma'ne", "你好吗呢", 0);
        PinyinContext c(ime.get());
        c.setUseShuangpin(shuangpin);
        for (size_t minimum = 0; minimum <= 4; minimum++) {
            ime->setPartialSpLength(minimum);
            for (const auto &[keys, word] :
                 {std::pair{"nh", "你好"}, {"nhm", "你好吗"}, {"nhmn", "你好吗呢"}}) {
                c.clear();
                // Exercise append and deletion across the threshold, including
                // caches populated while the initial was still the final key.
                for (const char key : std::string(keys)) c.type(std::string(1, key));
                FCITX_ASSERT(c.candidateSet().contains(word) ==
                             (minimum > 0 && std::string(keys).size() >= minimum))
                    << shuangpin << " " << minimum << " " << keys;
            }
            c.erase(2, c.size());
            FCITX_ASSERT(c.candidateSet().contains("你好") ==
                         (minimum > 0 && minimum <= 2));
            c.clear();
            c.type(shuangpin ? "nihc" : "nihao");
            FCITX_ASSERT(c.candidateSet().contains("你好"));
            c.clear();
            c.type("n");
            FCITX_ASSERT(c.candidateSet().contains("你"));
            FCITX_ASSERT(!c.candidateSet().contains("你好"));
            c.clear();
            c.type("nih");
            // An unfinished final syllable is completion in both modes,
            // independently of the abbreviation switch and threshold.
            FCITX_ASSERT(c.candidateSet().contains("你好"))
                << shuangpin << " " << minimum;
            // Appending makes h an interior initial; deleting restores the
            // unfinished final without retaining its interior matches.
            c.type("n");
            FCITX_ASSERT(c.candidateSet().contains("你好") == (minimum > 0))
                << shuangpin << " " << minimum;
            c.backspace();
            FCITX_ASSERT(c.candidateSet().contains("你好"))
                << shuangpin << " " << minimum;
        }
        ime->setPartialSpLength(0);
        c.type("n'h");
        FCITX_ASSERT(!c.candidateSet().contains("你好"));
        c.clear();
        c.type(shuangpin ? "nihcnh" : "nihaonh");
        const auto first = std::ranges::find(c.candidates(), "你好", &SentenceResult::toString);
        FCITX_ASSERT(first != c.candidates().end());
        c.select(std::distance(c.candidates().begin(), first));
        FCITX_ASSERT(!c.candidateSet().contains("你好"));
        c.clear();
        c.type(shuangpin ? "nihcn" : "nihaon");
        const auto prefix = std::ranges::find(c.candidates(), "你好", &SentenceResult::toString);
        FCITX_ASSERT(prefix != c.candidates().end());
        c.select(std::distance(c.candidates().begin(), prefix));
        FCITX_ASSERT(c.candidateSet().contains("你"));
    }
}

void testCompletionBoundaries() {
    auto ime = makeIME();
    ime->setPartialSpLength(0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "ni", "你", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "hao", "好", 0);
    ime->setFuzzyFlags(PinyinFuzzyFlag::None);
    for (const bool shuangpin : {false, true}) {
        PinyinContext c(ime.get());
        c.setUseShuangpin(shuangpin);

        // Completion remains available with all fuzzy matching disabled.
        c.type("nih");
        FCITX_ASSERT(c.candidateSet().contains("你好"));
        c.clear();
        c.type("n'h");
        FCITX_ASSERT(!c.candidateSet().contains("你好"));

        // Match offsets remain absolute after a prefix has been selected.
        c.clear();
        c.type(shuangpin ? "nihcnihn" : "nihaonihn");
        const auto prefix = std::ranges::find(c.candidates(), "你好",
                                              &SentenceResult::toString);
        FCITX_ASSERT(prefix != c.candidates().end());
        c.select(std::distance(c.candidates().begin(), prefix));
        FCITX_ASSERT(c.selectedLength() == (shuangpin ? 4 : 5));
        FCITX_ASSERT(!c.candidateSet().contains("你好"));
        c.backspace();
        FCITX_ASSERT(c.candidateSet().contains("你好"));

        if (shuangpin) {
            // A confirmed initial has a deliberate syllable boundary.
            c.clear();
            c.type("n");
            FCITX_ASSERT(c.candidateSet().contains("你"));
            FCITX_ASSERT(c.selectSyllable(
                0, 1, PinyinSyllable(PinyinInitial::N, PinyinFinal::Invalid)));
            c.type("hc");
            FCITX_ASSERT(c.candidateSet().contains("你好"));
        }
    }
}

std::unique_ptr<PinyinIME> makeRecoveryIME() {
    auto ime = makeIME();
    auto correction = std::make_shared<PinyinCorrectionProfile>(
        BuiltinPinyinCorrectionProfile::Qwerty);
    ime->setCorrectionProfile(correction);
    ime->setShuangpinProfile(std::make_shared<ShuangpinProfile>(
        ShuangpinBuiltinProfile::Xiaohe, correction.get()));
    ime->setFuzzyFlags({PinyinFuzzyFlag::Correction, PinyinFuzzyFlag::PartialSp});
    ime->dict()->addWord(PinyinDictionary::SystemDict, "fei'yi", "非遗", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "fei'yi", "非议", -1);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "fei'yi", "飞蚁", -2);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "fei'yi", "非夷", -3);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "fei'fei", "菲菲", 0);
    return ime;
}

void testShuangpinRecovery() {
    auto ime = makeRecoveryIME();
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    c.type("fqyi");
    const auto originalCandidates = c.candidates();
    const auto offset = c.nextSyllableOffset();
    const auto cursor = c.cursor();
    const auto recovery = c.shuangpinRecoveryCandidates();
    FCITX_ASSERT(!recovery.empty());
    FCITX_ASSERT(recovery.front().word == "非遗") << recovery.front().word;
    FCITX_ASSERT(recovery.front().inputLength == 4);
    FCITX_ASSERT(PinyinEncoder::decodeFullPinyin(recovery.front().encodedPinyin) ==
                 "fei'yi");
    FCITX_ASSERT(recovery.size() <= 3);
    FCITX_ASSERT(c.shuangpinRecoveryCandidates(1).size() == 1);
    FCITX_ASSERT(c.shuangpinRecoveryCandidates(0).empty());
    FCITX_ASSERT(c.userInput() == "fqyi" && c.cursor() == cursor &&
                 c.nextSyllableOffset() == offset && !c.selected());
    FCITX_ASSERT(!c.cancelSyllable());
    FCITX_ASSERT(c.candidates().size() == originalCandidates.size());
    for (size_t i = 0; i < originalCandidates.size(); ++i) {
        FCITX_ASSERT(c.candidates()[i].toString() == originalCandidates[i].toString());
    }
    FCITX_ASSERT(ime->model()->history().rawUnigramFrequency({"非遗", recovery.front().encodedPinyin}) == 0);
    c.selectCustom(recovery.front().inputLength, recovery.front().word,
                   recovery.front().encodedPinyin);
    FCITX_ASSERT(c.selected() && c.selectedLength() == 4 && c.sentence() == "非遗");
    FCITX_ASSERT(c.selectedFullPinyin() == "fei'yi");
    c.learn();
    FCITX_ASSERT(ime->model()->history().rawUnigramFrequency({"非遗", recovery.front().encodedPinyin}) > 0);

    c.clear();
    c.type("fqfq");
    const auto twice = c.shuangpinRecoveryCandidates();
    FCITX_ASSERT(!twice.empty() && twice.front().word == "菲菲");
    FCITX_ASSERT(twice.front().inputLength == 4);
    c.type("fq");
    FCITX_ASSERT(c.shuangpinRecoveryCandidates().empty());

    // Explicit separators preserve the original consumption range.
    c.clear();
    c.type("fq'yi");
    const auto separated = c.shuangpinRecoveryCandidates();
    FCITX_ASSERT(!separated.empty() && separated.front().inputLength == 5);
    FCITX_ASSERT(separated.front().word == "非遗");

    // Selected Chinese prefixes become language context, not consumed keys.
    c.clear();
    c.type("nifqyi");
    const auto ni = PinyinEncoder::encodeFullPinyin("ni");
    c.selectCustom(2, "你", std::string_view(ni.data(), ni.size()));
    const auto suffix = c.shuangpinRecoveryCandidates();
    FCITX_ASSERT(!suffix.empty() && suffix.front().word == "非遗" &&
                 suffix.front().inputLength == 4);
    c.selectCustom(4, suffix.front().word, suffix.front().encodedPinyin);
    FCITX_ASSERT(c.selected() && c.sentence() == "你非遗");
}

// Deliberately make the pre-EOS and completed-sentence rankings disagree.
class RecoveryEndModel : public UserLanguageModel {
public:
    WordIndex endSentence() const override { return 999; }
    WordIndex index(std::string_view word) const override {
        return word == "非遗" ? 1 : word == "非议" ? 2 : 3;
    }
    bool isUnknown(WordIndex, std::string_view) const override { return false; }
    float score(const State &state, const WordNode &word, State &out) const override {
        out = state;
        if (word.idx() == endSentence()) {
            return state[0] == 1 ? -10.0F : 0.0F;
        }
        out[0] = static_cast<char>(word.idx());
        return word.word() == "非遗" ? 0.0F : -1.0F;
    }
};

void testRecoveryUsesCompleteSentenceScores() {
    auto ime = std::make_unique<PinyinIME>(
        std::make_unique<PinyinDictionary>(), std::make_unique<RecoveryEndModel>());
    PinyinCorrectionProfile correction(BuiltinPinyinCorrectionProfile::Qwerty);
    ime->setShuangpinProfile(std::make_shared<ShuangpinProfile>(
        ShuangpinBuiltinProfile::Xiaohe, &correction));
    ime->setFuzzyFlags(PinyinFuzzyFlag::Correction);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "fei'yi", "非遗", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "fei'yi", "非议", 0);
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    c.type("fqyi");
    const auto results = c.shuangpinRecoveryCandidates();
    FCITX_ASSERT(!results.empty() && results.front().word == "非议");
}

void testRecoverySchemesAndReadings() {
    auto ime = makeRecoveryIME();
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    PinyinCorrectionProfile correction(BuiltinPinyinCorrectionProfile::Qwerty);
    std::stringstream definition;
    definition << "方案名称=Recovery test\n=*\nfei=fw\nfa=fw\nyi=yi\n";
    auto custom = std::make_shared<ShuangpinProfile>(definition, &correction);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "fa'yi", "非遗", -0.1F);
    c.setShuangpinProfile(custom);
    c.type("fqyi");
    const auto results = c.shuangpinRecoveryCandidates();
    FCITX_ASSERT(std::ranges::count(results, std::string("非遗"),
                                    &ShuangpinRecoveryCandidate::word) == 2);
    FCITX_ASSERT(results[0].encodedPinyin != results[1].encodedPinyin);
    c.setShuangpinProfile(std::make_shared<ShuangpinProfile>(
        *custom, std::unordered_map<char, char>{{'f', 'f'}, {'w', 'w'},
                                                {'q', 'q'}, {'y', 'y'}, {'i', 'i'}}));
    c.type("fqyi");
    FCITX_ASSERT(c.shuangpinRecoveryCandidates().empty());
    c.setShuangpinProfile(std::make_shared<ShuangpinProfile>(
        ShuangpinBuiltinProfile::Ziranma, &correction));
    c.type("fxyi"); // Natural Code uses fz for fei; x is adjacent to z.
    FCITX_ASSERT(!c.shuangpinRecoveryCandidates().empty());
    std::stringstream changedDefinition;
    changedDefinition << "方案名称=Changed recovery\n=*\nfei=fe\nyi=yi\n";
    c.setShuangpinProfile(std::make_shared<ShuangpinProfile>(
        changedDefinition, &correction));
    c.type("fqyi");
    FCITX_ASSERT(c.shuangpinRecoveryCandidates().empty());
}

void testShuangpinRecoveryEditsAndOptions() {
    auto ime = makeRecoveryIME();
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    c.type("fqyi");
    const PinyinSyllable fei(PinyinInitial::F, PinyinFinal::EI);
    FCITX_ASSERT(c.selectSyllable(0, 2, fei));
    FCITX_ASSERT(!c.shuangpinRecoveryCandidates().empty());
    FCITX_ASSERT(c.nextSyllableOffset() == 2 && c.cancelSyllable());
    FCITX_ASSERT(c.nextSyllableOffset() == 0);
    c.setCursor(2);
    FCITX_ASSERT(c.shuangpinRecoveryCandidates().empty());
    c.setCursor(4);
    FCITX_ASSERT(!c.shuangpinRecoveryCandidates().empty());
    c.erase(3, 4);
    FCITX_ASSERT(c.userInput() == "fqy" && c.shuangpinRecoveryCandidates().empty());
    c.type("i");
    FCITX_ASSERT(!c.shuangpinRecoveryCandidates().empty());
    c.setCorrectionEnabled(false);
    FCITX_ASSERT(c.shuangpinRecoveryCandidates().empty());
    c.setCorrectionEnabled(true);
    FCITX_ASSERT(!c.shuangpinRecoveryCandidates().empty());
    ime->setFuzzyFlags(PinyinFuzzyFlag::PartialSp);
    c.type("fqyi");
    FCITX_ASSERT(c.shuangpinRecoveryCandidates().empty());
    ime->setFuzzyFlags(PinyinFuzzyFlag::Correction);
    for (const auto *keys : {"fwyi", "fqy", "fq", "f'qyi", "Fqyi"}) {
        c.clear();
        c.type(keys);
        FCITX_ASSERT(c.shuangpinRecoveryCandidates().empty()) << keys;
    }
    c.setUseShuangpin(false);
    c.type("fqyi");
    FCITX_ASSERT(c.shuangpinRecoveryCandidates().empty());
}

float completeScore(PinyinContext &context, const SentenceResult &candidate) {
    auto *model = context.ime()->model();
    State state = context.state();
    float score = 0;
    for (const auto *node : candidate.sentence()) {
        State next;
        score += model->score(state, *node, next) + node->cost();
        state = next;
    }
    State next;
    PinyinLatticeNode eos("", model->endSentence(),
                         {candidate.sentence().back()->to(), nullptr},
                         model->nullState(), 0, nullptr);
    return score + model->score(state, eos, next);
}

void expectOrdinaryScoreOrder(PinyinContext &context) {
    const auto &candidates = context.candidates();
    for (size_t i = 0; i < candidates.size(); ++i) {
        const auto &candidate = candidates[i];
        if (candidate.sentence().empty()) {
            continue;
        }
        // Compute the original first-edge distance independently of the
        // per-update cache, including partial candidates and edited suffixes.
        size_t distance = 0;
        const auto *endpoint = candidate.sentence().back()->to();
        while (!endpoint->nexts().empty()) {
            endpoint = &endpoint->nexts().front();
            ++distance;
        }
        const auto penalty = context.ime()->model()->unknownPenalty() /
                             PINYIN_DISTANCE_PENALTY_FACTOR;
        const auto expected = completeScore(context, candidate) +
                              static_cast<float>(distance) * penalty;
        FCITX_ASSERT(std::abs(candidate.score() - expected) < 0.0001F);
        if (i) {
            FCITX_ASSERT(candidates[i - 1].score() >= candidate.score());
        }
    }
}

void expectCompleteRawPreedit(PinyinContext &context,
                              std::string_view selected = {}) {
    const auto input = context.userInput();
    const auto selectedLength = context.selectedLength();
    for (size_t cursor = selectedLength; cursor <= context.size(); ++cursor) {
        context.setCursor(cursor);
        const auto [preedit, mappedCursor] =
            context.preeditWithCursor(PinyinPreeditMode::RawText);
        std::string raw;
        size_t rawCursor = 0;
        for (size_t i = 0; i < preedit.size(); ++i) {
            if (preedit[i] != ' ') {
                raw += preedit[i];
                if (i < mappedCursor) ++rawCursor;
            }
        }
        FCITX_ASSERT(raw == std::string(selected) +
                                input.substr(selectedLength)) << preedit;
        FCITX_ASSERT(rawCursor == selected.size() + cursor - selectedLength)
            << preedit << " cursor=" << cursor << " mapped=" << mappedCursor;
        FCITX_ASSERT(context.userInput() == input);
        FCITX_ASSERT(context.cursor() == cursor);
        const auto [pinyin, pinyinCursor] =
            context.preeditWithCursor(PinyinPreeditMode::Pinyin);
        FCITX_ASSERT(pinyinCursor <= pinyin.size());
        if (cursor == context.size()) {
            FCITX_ASSERT(pinyinCursor == pinyin.size());
        }
    }
}

void testPartialFirstPreservesCompletePreedit() {
    auto ime = makeIME();
    ime->setFuzzyFlags(PinyinFuzzyFlag::None);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "ni", "你", 1000);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "hao", "好", -1000);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "ni'hao", "你好", -1000);
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    c.type("nihc");
    FCITX_ASSERT(c.candidates().front().sentence().back()->to()->index() < c.size());
    const auto first = c.candidates().front().toString();
    expectCompleteRawPreedit(c);
    FCITX_ASSERT(c.candidates().front().toString() == first);
    c.setCursor(c.size());
    FCITX_ASSERT(c.pinyinBeforeCursor() == 2);
    c.setCursor(2);
    FCITX_ASSERT(c.pinyinAfterCursor() == 4);
    c.setMaxSentenceLength(1);
    FCITX_ASSERT(!c.type("n"));
    FCITX_ASSERT(c.userInput() == "nihc");
    c.setMaxSentenceLength(-1);
    // A limited list can contain no full path. Its uncovered suffix still
    // renders verbatim and supports every source cursor position.
    c.clear();
    ime->setWordCandidateLimit(1);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "ni'hao", "你好", 1000);
    c.type("nihcqqqq");
    FCITX_ASSERT(std::ranges::none_of(c.candidates(), [&c](const auto &candidate) {
        return candidate.sentence().back()->to()->index() == c.size();
    }));
    expectCompleteRawPreedit(c);
    FCITX_ASSERT(c.pinyinBeforeCursor() >= 4);
    c.setCursor(6);
    FCITX_ASSERT(c.pinyinAfterCursor() > 6);
    c.setCursor(c.size());
    const auto ni = PinyinEncoder::encodeFullPinyin("ni");
    c.selectCustom(2, "你", std::string_view(ni.data(), ni.size()));
    expectCompleteRawPreedit(c, "你");

    // Selecting the final candidate leaves the old segment graph available,
    // but there is no remaining source input to render, navigate, or count.
    c.clear();
    c.type("nihc");
    const auto nihao = PinyinEncoder::encodeFullPinyin("ni'hao");
    c.selectCustom(4, "你好", std::string_view(nihao.data(), nihao.size()));
    FCITX_ASSERT(c.selected());
    for (const auto mode : {PinyinPreeditMode::RawText, PinyinPreeditMode::Pinyin}) {
        const auto [text, cursor] = c.preeditWithCursor(mode);
        FCITX_ASSERT(text == "你好" && cursor == text.size());
    }
    FCITX_ASSERT(c.pinyinBeforeCursor() == -1);
    FCITX_ASSERT(c.pinyinAfterCursor() == -1);
    c.setMaxSentenceLength(1);
    FCITX_ASSERT(c.type("n"));
    FCITX_ASSERT(c.userInput() == "nihcn");
    expectCompleteRawPreedit(c, "你好");
}

void testBestAbbreviationAcrossLengthsAndLimits() {
    auto ime = makeIME();
    ime->setFuzzyFlags({PinyinFuzzyFlag::PartialSp,
                        PinyinFuzzyFlag::DisableShuangpinInitialFuzzy});
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wei'shen'me'ne",
                         "为什么呢", -1);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wan'shen'me'ne",
                         "玩什么呢", -2);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wei'shen'me'ne'ni",
                         "为什么呢你", -1);
    // A normal four-key full parse must not suppress the abbreviation reserve.
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wu'min", "吴敏", 4);
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    for (const auto &[input, expected] :
         {std::pair{"wum", "为什么"}, std::pair{"wumn", "为什么呢"},
          std::pair{"wumnn", "为什么呢你"}}) {
        c.type(input);
        expectBestAbbreviation(c, expected);
        expectOrdinaryScoreOrder(c);
        c.clear();
    }
    ime->setWordCandidateLimit(1);
    c.type("wumn");
    expectBestAbbreviation(c, "为什么呢");
    FCITX_ASSERT(c.candidates().size() == 1);
    c.clear();
    ime->setWordCandidateLimit(0);
    ime->setPartialLongWordLimit(3);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wei'shen'me'ne",
                         "为什么呢", 10);
    c.type("wum");
    expectFirst(c, "为什么呢");
    FCITX_ASSERT(!c.isShuangpinAbbreviation(c.candidates().front()));
    expectBestAbbreviation(c, "为什么");
    expectOrdinaryScoreOrder(c);

    // The grouped layout also ranks by score, without a reserved abbreviation.
    const auto source = ime->shuangpinProfile();
    std::unordered_map<char, char> identity;
    for (char key = 'a'; key <= 'z'; ++key) identity.emplace(key, key);
    c.setShuangpinProfile(std::make_shared<ShuangpinProfile>(*source, identity));
    c.type("wum");
    expectFirst(c, "为什么呢");
    FCITX_ASSERT(c.candidateSet().contains("为什么"));
    expectOrdinaryScoreOrder(c);
    // With a stronger dictionary weight the abbreviation can also win on score.
    c.clear();
    ime->dict()->addWord(PinyinDictionary::SystemDict, "wei'shen'me", "为什么", 20);
    c.type("wum");
    expectFirst(c, "为什么");
    expectOrdinaryScoreOrder(c);
    expectCompleteRawPreedit(c);
    FCITX_ASSERT(std::ranges::none_of(c.candidates(), [&c](const auto &candidate) {
        return c.isShuangpinAbbreviation(candidate) ||
               c.isBestShuangpinAbbreviation(candidate);
    }));
}

void testBestAbbreviationSurvivesAnIdenticalCompletionPath() {
    auto ime = makeIME();
    ime->setPartialLongWordLimit(3);
    ime->dict()->addWord(PinyinDictionary::SystemDict,
                         "niao'niu'nian'ning", "鸟牛年宁", 10);
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    c.type("nnnn");
    // n/n/n/n and nn/n/n+completion have the same text and reading. Keep
    // the higher-scoring path once, but retain its abbreviation eligibility.
    expectBestAbbreviation(c, "鸟牛年宁");
    FCITX_ASSERT(std::ranges::count(c.candidates(), std::string("鸟牛年宁"),
                                    &SentenceResult::toString) == 1);
    expectOrdinaryScoreOrder(c);
}

void testLetterMatchesAreNotShuangpinAbbreviations() {
    auto ime = makeIME();
    ime->dict()->addWord(PinyinDictionary::SystemDict, "A'B'C", "ABC", 10);
    ime->setFuzzyFlags({PinyinFuzzyFlag::PartialSp, PinyinFuzzyFlag::Letter});
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    c.type("abc");
    FCITX_ASSERT(c.candidateSet().contains("ABC"));
    for (const auto &candidate : c.candidates()) {
        if (candidate.toString() == "ABC") {
            FCITX_ASSERT(!c.isShuangpinAbbreviation(candidate));
            FCITX_ASSERT(!c.isBestShuangpinAbbreviation(candidate));
        }
    }
}

void testAndroidDictionaryCompletionLearning() {
    const auto assets = std::filesystem::path(LIBIME_SOURCE_DIR) /
        "../../../../../../app/src/main/assets/usr/share/libime";
    if (!std::filesystem::exists(assets / "zh_CN.lm") ||
        !std::filesystem::exists(assets / "sc.dict")) {
        FCITX_INFO() << "Android dictionary regression unavailable outside Android checkout";
        return;
    }
    for (const auto &[input, completion, abbreviation] :
         {std::tuple{"wum", "雾霾", "为什么"},
          std::tuple{"vgr", "正如", "中国人"}}) {
        auto ime = std::make_unique<PinyinIME>(
            std::make_unique<PinyinDictionary>(),
            std::make_unique<UserLanguageModel>((assets / "zh_CN.lm").c_str()));
        std::ifstream dictionary(assets / "sc.dict", std::ios::binary);
        ime->dict()->load(PinyinDictionary::SystemDict, dictionary,
                          PinyinDictFormat::Binary);
        ime->setShuangpinProfile(std::make_shared<ShuangpinProfile>(
            ShuangpinBuiltinProfile::Xiaohe));
        ime->setFuzzyFlags({PinyinFuzzyFlag::PartialSp,
                            PinyinFuzzyFlag::DisableShuangpinInitialFuzzy});
        ime->setPartialSpLength(3);
        ime->setNBest(2);
        ime->setScoreFilter(1);
        PinyinContext c(ime.get());
        c.setUseShuangpin(true);
        c.type(input);
        expectBestAbbreviation(c, abbreviation);
        expectOrdinaryScoreOrder(c);
        const auto before = std::ranges::find(c.candidates(), completion,
                                              &SentenceResult::toString);
        FCITX_ASSERT(before != c.candidates().end());
        const auto oldScore = before->score();
        if (std::string_view(input) == "vgr") {
            FCITX_ASSERT(before->sentence().size() > 1);
        }
        choose(c, completion);
        c.type(input);
        expectFirst(c, completion);
        FCITX_ASSERT(c.candidates().front().score() > oldScore);
        expectBestAbbreviation(c, abbreviation);
        expectOrdinaryScoreOrder(c);
        const auto best = std::ranges::find(c.candidates(), abbreviation,
                                            &SentenceResult::toString);
        FCITX_ASSERT(best != c.candidates().end());
        FCITX_ASSERT(c.candidates().front().score() > best->score());
        // The first committed selection is sufficient; no two-use exception.
        if (std::string_view(input) == "vgr") {
            FCITX_ASSERT(c.ime()->model()->history().containsBigram("正", "如"));
        }
        c.clear();
        auto correction = std::make_shared<PinyinCorrectionProfile>(
            BuiltinPinyinCorrectionProfile::Qwerty);
        ime->setCorrectionProfile(correction);
        ime->setShuangpinProfile(std::make_shared<ShuangpinProfile>(
            ShuangpinBuiltinProfile::Xiaohe, correction.get()));
        ime->setFuzzyFlags({PinyinFuzzyFlag::Correction, PinyinFuzzyFlag::PartialSp});
        c.type("fqfq");
        expectCompleteRawPreedit(c);
        c.clear();
        c.type("uhfm");
        expectCompleteRawPreedit(c);
        const auto merchant = std::ranges::find(c.candidates(), "商",
                                                &SentenceResult::toString);
        FCITX_ASSERT(merchant != c.candidates().end());
        c.select(std::distance(c.candidates().begin(), merchant));
        FCITX_ASSERT(c.selectedLength() == 2);
        expectCompleteRawPreedit(c, "商");
    }
}

void testVowelInitialShuangpinAbbreviations() {
    auto ime = makeRecoveryIME();
    ime->setPartialSpLength(2);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "qin'ai", "亲爱", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "qin'er", "亲耳", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "qiu'ou", "求偶", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "qi'ou", "奇偶", -1);
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    for (const auto &[keys, word] :
         {std::pair{"qa", "亲爱"}, {"qe", "亲耳"}, {"qo", "求偶"}}) {
        c.type(keys);
        expectBestAbbreviation(c, word);
        if (std::string_view(keys) == "qo") {
            FCITX_ASSERT(c.candidateSet().contains("奇偶"));
            choose(c, word, false);
        } else {
            c.clear();
        }
    }
    // Vowel abbreviations obey the same switch and threshold as consonants.
    for (const size_t minimum : {0, 3, 4}) {
        ime->setPartialSpLength(minimum);
        c.type("qo");
        FCITX_ASSERT(!c.candidateSet().contains("求偶"));
        c.clear();
    }
    ime->setPartialSpLength(2);
    ime->setFuzzyFlags(PinyinFuzzyFlag::Correction);
    c.type("qo");
    FCITX_ASSERT(!c.candidateSet().contains("求偶"));
}

void testInvalidPairSingleCandidatesConsumeBothKeys() {
    auto ime = makeRecoveryIME();
    ime->setPartialSpLength(2);
    for (const auto &[pinyin, word] :
         {std::pair{"quan", "全"}, {"qu", "去"}, {"qian", "前"},
          {"qi", "齐"}, {"qie", "切"}, {"wo", "我"}, {"ni", "你"}}) {
        ime->dict()->addWord(PinyinDictionary::SystemDict, pinyin, word, 0);
    }
    ime->dict()->addWord(PinyinDictionary::SystemDict, "qiu'ou", "求偶", 0);
    PinyinContext c(ime.get());
    c.setUseShuangpin(true);
    c.type("q");
    FCITX_ASSERT(c.candidateSet().contains("全"));
    c.type("o");
    for (const auto *word : {"全", "去", "前"}) {
        FCITX_ASSERT(!c.candidateSet().contains(word)) << word;
    }
    for (const auto *word : {"齐", "切", "我"}) {
        FCITX_ASSERT(c.candidateSet().contains(word)) << word;
    }
    for (const auto &candidate : c.candidates()) {
        if (fcitx::utf8::length(candidate.toString()) != 1) {
            continue;
        }
        const auto pinyin = c.candidateFullPinyin(candidate);
        FCITX_ASSERT(pinyin == "qi" || pinyin == "qie" || pinyin == "wo")
            << candidate.toString() << " " << pinyin;
        FCITX_ASSERT(candidate.sentence().back()->to()->index() == 2);
    }
    FCITX_ASSERT(c.selectSyllable(
        0, 2, PinyinSyllable(PinyinInitial::Q, PinyinFinal::I)));
    FCITX_ASSERT(c.candidateSet().contains("齐"));
    FCITX_ASSERT(!c.candidateSet().contains("切"));
    FCITX_ASSERT(!c.candidateSet().contains("我"));
    FCITX_ASSERT(c.cancelSyllable());
    FCITX_ASSERT(c.candidateSet().contains("我"));
    c.backspace();
    FCITX_ASSERT(c.userInput() == "q");
    FCITX_ASSERT(c.candidateSet().contains("全"));
    // A deliberately confirmed one-key boundary remains a legal selection.
    FCITX_ASSERT(c.selectSyllable(
        0, 1, PinyinSyllable(PinyinInitial::Q, PinyinFinal::Invalid)));
    c.type("o");
    FCITX_ASSERT(c.candidateSet().contains("全"));

    // A confirmation retained for an already selected prefix does not
    // constrain the still-unconfirmed remaining pair.
    c.clear();
    c.type("niqo");
    FCITX_ASSERT(c.selectSyllable(
        0, 2, PinyinSyllable(PinyinInitial::N, PinyinFinal::I)));
    const auto prefix =
        std::ranges::find(c.candidates(), "你", &SentenceResult::toString);
    FCITX_ASSERT(prefix != c.candidates().end());
    c.select(std::distance(c.candidates().begin(), prefix));
    FCITX_ASSERT(c.selectedLength() == 2);
    FCITX_ASSERT(!c.candidateSet().contains("全"));
    expectBestAbbreviation(c, "求偶");
}

void testUvMappingWithoutTypos() {
    auto ime = makeIME();
    ime->dict()->addWord(PinyinDictionary::SystemDict, "yu", "鱼", 0);
    ime->dict()->addWord(PinyinDictionary::SystemDict, "ju", "句", 0);
    for (const bool shuangpin : {false, true}) {
        PinyinContext c(ime.get());
        c.setUseShuangpin(shuangpin);
        for (const auto &[keys, word] : {std::pair{"yv", "鱼"}, {"jv", "句"}}) {
            ime->setFuzzyFlags(PinyinFuzzyFlag::None);
            c.type(keys);
            FCITX_ASSERT(!c.candidateSet().contains(word));
            ime->setFuzzyFlags(PinyinFuzzyFlag::V_U);
            c.type(keys);
            FCITX_ASSERT(c.candidateSet().contains(word)) << keys << " " << shuangpin;
            c.clear();
        }
    }
}
} // namespace

int main() {
    testPartialLongWordCandidateLimit();
    testPromotionAndLearning();
    testThresholdAndModes();
    testBounds();
    testCandidateLimitAndExplicitBoundaries();
    testAutomaticInitialFuzzy();
    testGroupedInitialMatching();
    testContextCorrectionRestriction();
    testAbbreviationThresholds();
    testCompletionBoundaries();
    testUvMappingWithoutTypos();
    testPartialFirstPreservesCompletePreedit();
    testBestAbbreviationAcrossLengthsAndLimits();
    testAndroidDictionaryCompletionLearning();
    testLetterMatchesAreNotShuangpinAbbreviations();
    testBestAbbreviationSurvivesAnIdenticalCompletionPath();
    testVowelInitialShuangpinAbbreviations();
    testInvalidPairSingleCandidatesConsumeBothKeys();
    testShuangpinRecovery();
    testShuangpinRecoveryEditsAndOptions();
    testRecoveryUsesCompleteSentenceScores();
    testRecoverySchemesAndReadings();
}
