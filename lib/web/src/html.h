// HTML tokenizer and tree builder following the algorithms of the HTML
// standard (section "Parsing HTML documents"), with scripting disabled.
#pragma once

#include <functional>

#include "dom.h"
#include "encoding.h"

namespace web {

struct HtmlAttr {
    std::string name, value;
};

struct HtmlToken {
    enum Type : uint8_t { Character, StartTag, EndTag, Comment, Doctype, Eof } type = Eof;
    Tag tag = T_NONE;
    bool selfClosing = false;
    bool forceQuirks = false, hasPublic = false, hasSystem = false;
    std::string data;               // text, comment, tag name or doctype name
    std::string publicId, systemId;
    std::vector<HtmlAttr> attrs;
    const std::string* attr(sv name) const;
};

class HtmlTokenizer {
public:
    enum State : uint8_t { Data, Rcdata, Rawtext, ScriptData, Plaintext };
    void append(sv utf8);           // text with any newline convention
    void finish() { eof_ = true; }
    // Produces the next token.  False: more input is needed (never at the end
    // of input, where an Eof token is produced instead).
    bool next(HtmlToken& token);
    void setState(State s, sv endTagName = {}) { state_ = s; endTag_ = std::string(endTagName); }
    void allowCdata(bool allow) { cdata_ = allow; }
    size_t pendingBytes() const { return buf_.size() - pos_; }

private:
    enum Result { Ok, More, NotATag, Skip };
    Result lexMarkup(HtmlToken& t);
    Result lexTag(HtmlToken& t, size_t start, bool end);
    Result lexComment(HtmlToken& t);
    Result lexBogusComment(HtmlToken& t, size_t from);
    Result lexDoctype(HtmlToken& t);
    bool lexRawText(HtmlToken& t);
    // Decodes a character reference at buf_[i] == '&'; returns bytes consumed
    // (0 = not a reference).
    size_t charRef(size_t i, size_t end, bool inAttribute, std::string& out) const;
    void appendDecoded(std::string& out, size_t from, size_t to, bool inAttribute) const;
    size_t findEndTag(size_t from) const;

    std::string buf_;
    size_t pos_ = 0;
    size_t retryAt_ = 0;            // do not rescan a pending token before this size
    bool eof_ = false, cdata_ = false, pendingCr_ = false;
    State state_ = Data;
    std::string endTag_;            // name that ends the current raw text
};

class HtmlParser {
public:
    explicit HtmlParser(Document* doc);
    void feed(sv utf8);
    void finish();
    bool finished() const { return done_; }
    // Stops parsing for good (used when the document is restarted).
    void abort() { done_ = true; }

    // Called for <meta charset> / <meta http-equiv=content-type>.
    std::function<void(const Encoding&)> onEncoding;
    // Elements in the order they were inserted / closed since the lists were
    // last cleared by the owner.
    std::vector<Element*> inserted;
    std::vector<Element*> closed;

private:
    enum Mode : uint8_t {
        Initial, BeforeHtml, BeforeHead, InHead, InHeadNoscript, AfterHead, InBody, TextMode,
        InTable, InCaption, InColumnGroup, InTableBody, InRow, InCell, AfterBody, InFrameset, AfterFrameset, AfterAfterBody,
        AfterAfterFrameset,
    };
    struct Formatting {
        Element* element;           // nullptr = marker
    };

    void run();
    void process(HtmlToken& t);
    bool processInMode(Mode mode, HtmlToken& t);    // false = reprocess
    bool processForeign(HtmlToken& t);
    bool modeInitial(HtmlToken& t);
    bool modeBeforeHtml(HtmlToken& t);
    bool modeBeforeHead(HtmlToken& t);
    bool modeInHead(HtmlToken& t);
    bool modeInHeadNoscript(HtmlToken& t);
    bool modeAfterHead(HtmlToken& t);
    bool modeInBody(HtmlToken& t);
    bool modeText(HtmlToken& t);
    bool modeInTable(HtmlToken& t);
    bool modeInCaption(HtmlToken& t);
    bool modeInColumnGroup(HtmlToken& t);
    bool modeInTableBody(HtmlToken& t);
    bool modeInRow(HtmlToken& t);
    bool modeInCell(HtmlToken& t);
    bool modeAfterBody(HtmlToken& t);
    bool modeInFrameset(HtmlToken& t);
    bool modeAfterFrameset(HtmlToken& t);
    bool modeAfterAfter(HtmlToken& t);
    void bodyStartTag(HtmlToken& t);
    void bodyEndTag(HtmlToken& t);
    void anyOtherEndTag(const HtmlToken& t);

    Element* current() const { return open_.empty() ? nullptr : open_.back(); }
    Element* createFor(const HtmlToken& t, Namespace ns);
    Element* insertElement(const HtmlToken& t, Namespace ns = NS_HTML);
    void insertNode(Node* node, Element* overrideTarget = nullptr);
    void insertText(sv text);
    void insertComment(const HtmlToken& t, Node* parent = nullptr);
    void mergeAttributes(Element* e, const HtmlToken& t);
    void pop();
    void popUntil(Tag tag);
    void popUntilElement(Element* e);
    bool inStack(const Element* e) const;
    enum Scope { ScopeDefault, ScopeListItem, ScopeButton, ScopeTable };
    bool inScope(Tag tag, Scope scope = ScopeDefault) const;
    bool elementInScope(const Element* e) const;
    bool headingInScope() const;
    void generateImpliedEndTags(Tag except = T_NONE);
    void closeP();
    void pushFormatting(Element* e);
    void reconstructFormatting();
    void clearFormattingToMarker();
    void adoptionAgency(const HtmlToken& t);
    void clearStackToTable(int level);      // 0 table, 1 body, 2 row
    void closeCell();
    void resetInsertionMode();
    void rawText(HtmlToken& t, HtmlTokenizer::State state);
    void stop();

    Document* doc_;
    HtmlTokenizer tok_;
    Mode mode_ = Initial, originalMode_ = Initial;
    std::vector<Element*> open_;
    std::vector<Formatting> formatting_;
    Element* head_ = nullptr;
    Element* form_ = nullptr;
    bool framesetOk_ = true, fosterParenting_ = false, ignoreLf_ = false, done_ = false;
};

// One call for complete input that is already UTF-8.
void parseHtml(Document* doc, sv utf8);

// From encoding.cpp: named character reference lookup.
int lookupEntity(sv name, uint32_t cps[2], bool* legacy);

}  // namespace web
