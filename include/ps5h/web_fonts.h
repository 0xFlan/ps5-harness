#pragma once

namespace ps5h {

// CSS @font-face rules for the workspace. Each face asks for the console's
// Sony SST face first, then falls back to an embedded Hind face under the SIL
// Open Font License. The bytes travel in the page, so there is no font request
// and no CDN dependency.
const char* web_font_faces();

}  // namespace ps5h
