/*
 * SPDX-FileCopyrightText: 2017-2017 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef _FCITX_LIBIME_PINYIN_PINYINCONTEXT_H_
#define _FCITX_LIBIME_PINYIN_PINYINCONTEXT_H_

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>
#include <fcitx-utils/macros.h>
#include <libime/core/inputbuffer.h>
#include <libime/core/languagemodel.h>
#include <libime/core/lattice.h>
#include <libime/pinyin/libimepinyin_export.h>
#include <libime/pinyin/pinyinencoder.h>
#include "libime/core/historybigram.h"

namespace libime {
class PinyinIME;
class PinyinContextPrivate;
class ShuangpinProfile;
enum class PinyinPreeditMode;

/// An owned recovery hypothesis; it never refers to a temporary lattice.
struct ShuangpinRecoveryCandidate {
    std::string word;
    std::string encodedPinyin;
    size_t inputLength;
    float score = 0;
};

/// A displayed syllable and its absolute range in the original input.
struct PinyinPreeditSyllable {
    size_t from;
    size_t to;
    std::string text;
};

class LIBIMEPINYIN_EXPORT PinyinContext : public InputBuffer {
    friend class PinyinMatchState;

public:
    PinyinContext(PinyinIME *ime);
    virtual ~PinyinContext();

    void setUseShuangpin(bool sp);
    bool useShuangpin() const;

    /// Effective IME flags after this context's layout restriction.
    PinyinFuzzyFlags fuzzyFlags() const;
    /// Restrict neighbor correction without changing the shared IME setting.
    /// Changing the restriction re-decodes the current input.
    void setCorrectionEnabled(bool enabled);

    /// Override this context's profile. nullptr restores the shared IME
    /// profile. Changing the override clears only this context's composition.
    void setShuangpinProfile(std::shared_ptr<const ShuangpinProfile> profile);
    std::shared_ptr<const ShuangpinProfile> shuangpinProfile() const;

    /// First unconfirmed syllable in the original input, skipping separators
    /// and the prefix already selected as Chinese words.
    size_t nextSyllableOffset() const;
    /// Whether this exact input range has already been confirmed.
    bool syllableSelected(size_t from, size_t to) const;
    /// Whether any confirmed syllable overlaps this input range.
    bool hasSelectedSyllable(size_t from, size_t to) const;
    /// Confirm a pinyin or shuangpin syllable without replacing its input keys.
    bool selectSyllable(size_t from, size_t to, PinyinSyllable syllable);
    /// Undo the last confirmation at the input end, after subsequent input
    /// has been removed. Word selections must be cancelled separately.
    bool cancelSyllable();

    /// Decode complete ordinary shuangpin pairs with at most two invalid pairs.
    /// Uses the same normal-first, correction-second readings as the syllable
    /// actions, while leaving this context and shared IME options unchanged.
    /// Results consume the entire unselected input and are bounded to three.
    std::vector<ShuangpinRecoveryCandidate>
    shuangpinRecoveryCandidates(size_t limit = 3) const;

    void erase(size_t from, size_t to) override;
    void setCursor(size_t pos) override;

    int maxSentenceLength() const;
    void setMaxSentenceLength(int length);

    const std::vector<SentenceResult> &candidates() const;

    /// Ordinary (non-grouped) shuangpin abbreviations that consume all input
    /// with one key per encoded syllable. Explicit confirmations are excluded.
    bool isShuangpinAbbreviation(const SentenceResult &candidate) const;
    /// The highest-scoring abbreviation before the word-candidate limit, kept
    /// for frontend homepage reservation without changing the score order.
    bool isBestShuangpinAbbreviation(const SentenceResult &candidate) const;

    /**
     * Return the set of candidates, useful for deduplication.
     *
     * @see PinyinContext::candidates
     * @since 1.0.18
     */
    const std::unordered_set<std::string> &candidateSet() const;

    const std::vector<SentenceResult> &candidatesToCursor() const;

    /**
     * Return the set of candidates to current cursor.
     *
     * @see PinyinContext::candidatesToCursor
     * @since 1.0.18
     */
    const std::unordered_set<std::string> &candidatesToCursorSet() const;
    void select(size_t idx);
    void selectCandidatesToCursor(size_t idx);
    void cancel();
    bool cancelTill(size_t pos);

    /**
     * Create a custom selection
     *
     * This allows Engine to do make a custom selection that is not pinyin.
     *
     * @param inputLength the length of characters to match in the input
     * @param segment segment
     * @param encodedPinyin whether this segment has a pinyin
     * @since 1.1.7
     */
    void selectCustom(size_t inputLength, std::string_view segment,
                      std::string_view encodedPinyin = "");

    /// Whether the input is fully selected.
    bool selected() const;

    /// The sentence for this context, can be used as preedit.
    std::string sentence() const {
        const auto &c = candidates();
        if (!c.empty()) {
            return selectedSentence() + c[0].toString();
        }
        return selectedSentence();
    }

    std::string preedit(PinyinPreeditMode mode) const;

    /// Mixed preedit (selected hanzi + pinyin).
    std::pair<std::string, size_t>
    preeditWithCursor(PinyinPreeditMode mode) const;
    std::pair<std::string, size_t>
    preeditWithCursor(PinyinPreeditMode mode,
                      std::vector<PinyinPreeditSyllable> *syllables) const;

    std::string preedit() const;

    /// Mixed preedit (selected hanzi + pinyin).
    std::pair<std::string, size_t> preeditWithCursor() const;

    /// Selected hanzi.
    std::string selectedSentence() const;

    /// Selected pinyin length.
    size_t selectedLength() const;

    /// Selected hanzi segments.
    std::vector<std::string> selectedWords() const;

    /// Selected hanzi with encoded pinyin
    std::vector<HistoryBigram::WordWithCode> selectedWordsWithPinyin() const;

    /// Get the full pinyin string of the selected part.
    std::string selectedFullPinyin() const;

    /// Get the full pinyin string of certain candidate.
    std::string candidateFullPinyin(size_t i) const;

    /// Get the full pinyin string of certain candidate.
    std::string candidateFullPinyin(const SentenceResult &candidate) const;

    /// Add the selected part to history if selected() == true.
    void learn();

    /// Return the position of last pinyin. E.g. 你h|ao, return the offset
    /// before h.
    int pinyinBeforeCursor() const;

    /// Return the position of last pinyin. E.g. 你h|ao, return the offset after
    /// h.
    int pinyinAfterCursor() const;

    PinyinIME *ime() const;

    /**
     * Opaque language model state for the current context and selection.
     *
     * Note: The returned State may reference internal nodes of this
     * PinyinContext and becomes invalid when context words, selection, or the
     * input buffer are modified or cleared.
     */
    State state() const;

    /**
     * Set context words for better prediction.
     * @param contextWords The context words.
     * @since 1.1.13
     */
    void setContextWords(const std::vector<std::string> &contextWords);

    /**
     * Clear context words.
     * @since 1.1.13
     */
    void clearContextWords();

    /**
     * Append context words for better prediction.
     * @param contextWords The context words.
     * @since 1.1.13
     */
    void appendContextWords(const std::vector<std::string> &contextWords);

    /**
     * Get context words for better prediction.
     * @return current context words
     * @since 1.1.13
     */
    std::vector<std::string> contextWords() const;

    /**
     * Set context words with pinyin for better prediction.
     * @param contextWordsWithPinyin The context words with encoded pinyin.
     * @since 1.1.14
     */
    void setContextWordsWithPinyin(
        const std::vector<HistoryBigram::WordWithCode> &contextWordsWithPinyin);

    /**
     * Append context words with pinyin for better prediction.
     * @param contextWordsWithPinyin The context words with pinyin.
     * @since 1.1.14
     */
    void appendContextWordsWithPinyin(
        const std::vector<HistoryBigram::WordWithCode> &contextWordsWithPinyin);

    /**
     * Get context words with pinyin for better prediction.
     * @return current context words with pinyin
     * @since 1.1.14
     */
    std::vector<HistoryBigram::WordWithCode> contextWordsWithPinyin() const;

protected:
    bool typeImpl(const char *s, size_t length) override;

private:
    bool hasSyllableConstraints() const;
    bool
    constrainSyllables(size_t from, size_t to,
                       MatchedPinyinSyllablesWithFuzzyFlags &syllables) const;
    void update();
    bool learnWord();
    std::unique_ptr<PinyinContextPrivate> d_ptr;
    FCITX_DECLARE_PRIVATE(PinyinContext);
};
} // namespace libime

#endif // _FCITX_LIBIME_PINYIN_PINYINCONTEXT_H_
