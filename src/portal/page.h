#pragma once

// Viewer page (src/portal/www/index.html), recordings gallery
// (src/portal/www/recordings.html) and its stylesheet (recordings.css),
// embedded at build time by cmake/embed_file.cmake into <build>/portal_page.c,
// portal_gallery.c and portal_gallery_css.c. A NUL
// byte follows each array but is not counted in its _len.
#ifdef __cplusplus
extern "C" {
#endif

extern const unsigned char portal_page_html[];
extern const unsigned int portal_page_html_len;
extern const unsigned char portal_gallery_html[];
extern const unsigned int portal_gallery_html_len;
extern const unsigned char portal_gallery_css[];
extern const unsigned int portal_gallery_css_len;

#ifdef __cplusplus
}
#endif
