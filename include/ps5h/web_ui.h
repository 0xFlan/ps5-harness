#pragma once

namespace ps5h {

// Self-contained HTML/CSS/JS. No CDN or external assets: the fonts are embedded
// in the page, so the console serves the same workspace with no internet
// dependency.
const char* web_ui_html();

}  // namespace ps5h
