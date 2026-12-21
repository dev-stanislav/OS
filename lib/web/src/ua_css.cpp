// The user agent style sheet: the rendering rules of the HTML standard plus
// the dimensions of form controls, which the engine draws in the Luma style.
#include "style.h"

namespace web {

const char* userAgentStylesheet() {
    return R"CSS(
html, body, address, article, aside, blockquote, center, dd, details, dialog, dir, div, dl,
dt, fieldset, figcaption, figure, footer, form, h1, h2, h3, h4, h5, h6, header, hgroup, hr,
legend, listing, main, menu, nav, ol, p, plaintext, pre, search, section, summary, ul, xmp,
optgroup, frameset, noframes, marquee { display: block }
[hidden], area, base, basefont, datalist, head, link, meta, noembed, param, rp, script,
style, template, title, source, track, frame, dialog:not([open]) { display: none !important }
noscript { display: inline }
html { color: #000; }
body { margin: 8px }
address { font-style: italic }
blockquote, figure { margin: 1em 40px }
center { text-align: -webkit-center }
p, dl { margin: 1em 0 }
pre, listing, plaintext, xmp { margin: 1em 0; white-space: pre; font-family: monospace; font-size: 13px }
dd { margin-left: 40px }
dir, menu, ol, ul { margin: 1em 0; padding-left: 40px; list-style-type: disc }
ol { list-style-type: decimal }
:is(dir, menu, ol, ul) :is(dir, menu, ol, ul) { margin-top: 0; margin-bottom: 0 }
:is(dir, menu, ol, ul) :is(dir, menu, ul) { list-style-type: circle }
:is(dir, menu, ol, ul) :is(dir, menu, ol, ul) :is(dir, menu, ul) { list-style-type: square }
li { display: list-item }
h1 { font-size: 2em; margin: 0.67em 0; font-weight: bold }
h2 { font-size: 1.5em; margin: 0.83em 0; font-weight: bold }
h3 { font-size: 1.17em; margin: 1em 0; font-weight: bold }
h4 { font-size: 1em; margin: 1.33em 0; font-weight: bold }
h5 { font-size: 0.83em; margin: 1.67em 0; font-weight: bold }
h6 { font-size: 0.67em; margin: 2.33em 0; font-weight: bold }
:is(article, aside, nav, section) h1 { font-size: 1.5em; margin: 0.83em 0 }
:is(article, aside, nav, section) :is(article, aside, nav, section) h1 { font-size: 1.17em; margin: 1em 0 }
hr { border: 1px inset #9a9a9a; margin: 0.5em auto; overflow: hidden; color: #9a9a9a }
b, strong, th { font-weight: bold }
i, cite, em, var, dfn { font-style: italic }
code, kbd, samp, tt { font-family: monospace; font-size: 13px }
:is(pre, h1, h2, h3, h4, h5, h6, code, kbd, samp, tt) :is(code, kbd, samp, tt) { font-size: 1em }
big { font-size: larger }
small { font-size: smaller }
sub { vertical-align: sub; font-size: smaller }
sup { vertical-align: super; font-size: smaller }
u, ins { text-decoration: underline }
s, strike, del { text-decoration: line-through }
mark { background-color: #ffff00; color: #000 }
abbr[title], acronym[title] { text-decoration: underline dotted }
nobr { white-space: nowrap }
a:any-link { color: #0000ee; text-decoration: underline; cursor: pointer }
a:visited { color: #551a8b }
a:any-link:active { color: #ff0000 }
:focus-visible { outline: 2px solid #0b6e84; outline-offset: 1px }
q::before { content: open-quote }
q::after { content: close-quote }
br { display: inline }
wbr { display: inline }
ruby, rt { display: inline }
rt { font-size: 50% }
img, video, canvas, iframe, embed, object, svg { display: inline-block }
iframe { border: 2px inset #9a9a9a; width: 300px; height: 150px }
video, canvas { width: 300px; height: 150px }
audio { display: none }
audio[controls] { display: inline-block; width: 300px; height: 40px }
dialog { position: absolute; left: 0; right: 0; width: fit-content; height: fit-content; margin: auto;
  border: 1px solid #8f897e; border-radius: 10px; padding: 16px; background: #fff; color: #26231f;
  box-shadow: 0 10px 28px rgba(24, 18, 10, 0.22), 0 2px 6px rgba(24, 18, 10, 0.12) }
details > summary { display: list-item; list-style: disclosure-closed inside; cursor: default }
details[open] > summary { list-style-type: disclosure-open }
details:not([open]) > :not(summary) { display: none !important }

table { display: table; border-collapse: separate; border-spacing: 2px; box-sizing: border-box;
  text-indent: 0; border-color: #808080 }
caption { display: table-caption; text-align: center }
colgroup { display: table-column-group }
col { display: table-column }
thead { display: table-header-group; vertical-align: middle }
tbody { display: table-row-group; vertical-align: middle }
tfoot { display: table-footer-group; vertical-align: middle }
tr { display: table-row; vertical-align: inherit }
td, th { display: table-cell; vertical-align: inherit; padding: 1px }
th { text-align: center }
thead, tbody, tfoot, tr, td, th { border-color: inherit }

form { margin: 0 }
fieldset { margin: 0 2px; padding: 0.35em 0.75em 0.625em; border: 2px groove #c0c0c0; min-width: min-content }
legend { padding: 0 2px }
label { cursor: default }
input, select, button, textarea { display: inline-block; font: 13px sans-serif; color: #26231f;
  letter-spacing: normal; word-spacing: normal; text-transform: none; text-indent: 0;
  text-shadow: none; text-align: start; line-height: normal; box-sizing: border-box;
  white-space: nowrap; cursor: default; vertical-align: baseline; margin: 0 }
input { width: 180px; height: 28px; padding: 0 8px; border: 1px solid #8f897e; border-radius: 7px;
  background-color: #fff; cursor: text; overflow: hidden }
input[type=hidden i] { display: none !important }
input:is([type=checkbox i], [type=radio i]) { width: 16px; height: 16px; padding: 0; margin: 3px 4px 3px 3px;
  border-radius: 5px; cursor: default; vertical-align: -3px }
input[type=radio i] { border-radius: 50% }
input:is([type=submit i], [type=reset i], [type=button i], [type=file i], [type=image i]), button {
  width: auto; height: auto; min-height: 28px; padding: 4px 14px; border: 1px solid rgba(38, 35, 31, 0.2);
  border-radius: 7px; background-color: #fff; text-align: center; cursor: default; font-weight: 500;
  box-shadow: 0 1px 1px rgba(24, 18, 10, 0.06); white-space: nowrap }
button { white-space: normal }
input[type=image i] { padding: 0; border: none; background: none; box-shadow: none; min-height: 0 }
input[type=file i] { color: #a8a298 }
input[type=color i] { width: 44px; padding: 3px }
input[type=range i] { width: 130px; height: 20px; border: none; background: none; padding: 0; cursor: default }
input[type=number i] { width: 120px }
select { height: 28px; padding: 0 28px 0 10px; border: 1px solid rgba(38, 35, 31, 0.2); border-radius: 7px;
  background-color: #fff; font-weight: 500; box-shadow: 0 1px 1px rgba(24, 18, 10, 0.06); overflow: hidden }
select:is([multiple], [size]:not([size="1"])) { height: auto; padding: 2px; overflow-y: auto;
  border-color: #8f897e; font-weight: 400; box-shadow: none }
textarea { width: 240px; height: 60px; padding: 6px 8px; border: 1px solid #8f897e; border-radius: 7px;
  background-color: #fff; font-family: monospace; white-space: pre-wrap; overflow-wrap: break-word;
  cursor: text; overflow-y: auto; vertical-align: text-bottom; line-height: 18px }
:is(input, select, button, textarea):disabled { color: #a8a298; background-color: #f1efeb; cursor: default }
:is(input, textarea)::placeholder { color: #6e685f }
:is(input, select, textarea, button):focus-visible { outline: 2px solid #0b6e84; outline-offset: 0 }
option, optgroup { display: none }
select:is([multiple], [size]:not([size="1"])) :is(option, optgroup) { display: block; padding: 1px 6px;
  white-space: nowrap; min-height: 18px; border-radius: 5px }
select:is([multiple], [size]:not([size="1"])) optgroup { font-weight: 600 }
select:is([multiple], [size]:not([size="1"])) optgroup > option { padding-left: 18px; font-weight: 400 }
meter, progress { display: inline-block; width: 160px; height: 8px; vertical-align: middle;
  border-radius: 4px; background-color: rgba(38, 35, 31, 0.12) }
[dir=rtl i] { direction: rtl }
[dir=ltr i] { direction: ltr }
)CSS";
}

// Rules for documents in quirks mode (tables do not inherit font properties).
const char* quirksStylesheet() {
    return R"CSS(
table { font-size: medium; font-weight: normal; font-style: normal; text-align: start;
  white-space: normal; line-height: normal; color: inherit }
)CSS";
}

// Overrides for the dark colour scheme: only the engine's own surfaces
// (controls and the default text and link colours) change; pages that do not
// declare support keep their light design.
const char* darkStylesheet() {
    return R"CSS(
a:any-link { color: #6cc6d8 }
a:visited { color: #b9abeb }
input, select, button, textarea { color: #f2f0ec }
input, textarea { background-color: #1c1b1a; border-color: #837e75 }
input:is([type=submit i], [type=reset i], [type=button i], [type=file i]), button, select {
  background-color: #43403c; border-color: rgba(255, 255, 255, 0.1); box-shadow: 0 1px 1px rgba(0, 0, 0, 0.2) }
:is(input, select, button, textarea):disabled { color: #69655e; background-color: #302e2b }
:is(input, textarea)::placeholder { color: #a19b90 }
dialog { background: #302e2b; color: #f2f0ec; border-color: #837e75 }
mark { background-color: #966405; color: #fff }
:focus-visible { outline-color: #6cc6d8 }
)CSS";
}

}  // namespace web
