/* Files compiled into the programs, so nothing has to be found at run time. */
#if defined(__ELF__)
.section .note.GNU-stack,"",%progbits
.section .rodata
#endif
.macro asset name file
.global \name\()_start
.global \name\()_end
.balign 16
\name\()_start:
.incbin "\file"
\name\()_end:
.byte 0
.endm
#ifdef LEXICON
asset lexicon "voice/lexicon.txt"
#endif
#ifdef UI
asset ui_html "ui/index.html"
asset ui_css "ui/style.css"
asset ui_js "ui/app.js"
asset ui_import "ui/import.js"
asset ui_arch "ui/arch.js"
asset ui_binny "ui/binny.js"
asset ui_visual "ui/visual.html"
asset set_software "experts/software.txt"
asset set_writing "experts/writing.txt"
asset set_security "experts/security.txt"
asset set_guide "experts/guide.md"
asset binny_sh "scripts/binny.sh"
#endif
