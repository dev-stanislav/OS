// HTML parser tests.  data/tree.dat holds inputs taken from the examples of
// the HTML standard (and the classic error cases around them) together with
// the tree that Chromium's parser builds for them (reference/gen_tree.js).
#include "html.h"
#include "test.h"

using namespace web;

static std::string parseDump(std::string_view html) {
    Document doc;
    parseHtml(&doc, html);
    return dumpTree(&doc);
}

TEST(html_tree_reference) {
    bool ok;
    std::string data = readFile("tests/host/web/data/tree.dat", &ok);
    CHECK(ok);
    size_t count = 0, pos = 0;
    while ((pos = data.find("#data\n", pos)) != std::string::npos) {
        size_t docMark = data.find("\n#document\n", pos);
        if (docMark == std::string::npos) break;
        std::string input = data.substr(pos + 6, docMark - pos - 6);
        size_t expStart = docMark + 11;
        size_t next = data.find("\n#data\n", expStart);
        std::string expected = data.substr(expStart, next == std::string::npos ? std::string::npos
                                                                               : next + 1 - expStart);
        while (expected.size() >= 2 && expected.substr(expected.size() - 2) == "\n\n") expected.pop_back();
        std::string got = parseDump(input);
        if (got != expected) {
            printf("    tree mismatch for input:\n%s\n--- expected\n%s--- got\n%s", input.c_str(),
                   expected.c_str(), got.c_str());
            g_failures++;
        }
        // The same input fed in small pieces must give the same tree.
        for (size_t chunk : {1u, 3u, 7u}) {
            Document doc;
            HtmlParser parser(&doc);
            for (size_t i = 0; i < input.size(); i += chunk)
                parser.feed(std::string_view(input).substr(i, chunk));
            parser.finish();
            if (dumpTree(&doc) != got) {
                printf("    chunked parse (%zu) differs for input:\n%s\n", chunk, input.c_str());
                g_failures++;
            }
        }
        count++;
        pos = expStart;
    }
    if (g_verbose) printf("    %zu trees\n", count);
    CHECK(count > 100);
}

TEST(html_processing_instruction_is_comment) {
    // The standard turns "<?...>" into a comment.
    CHECK_EQ(parseDump("<?php echo 1 ?>y"),
             std::string("| <!-- ?php echo 1 ? -->\n| <html>\n|   <head>\n|   <body>\n|     \"y\"\n"));
}
