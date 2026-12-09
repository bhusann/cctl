/*
 * cctl_skill.inc - embeds SKILL.md into the binary for `cctl --am`.
 *
 * SKILL.md is pulled in verbatim at compile time via the assembler's
 * .incbin directive, so there is no generated file to keep in sync and no
 * python dependency. SKILL.md is listed in the Makefile INCLUDES, so editing
 * it rebuilds cctl. The two symbols bracket the blob; the length is
 * cctl_skill_md_end - cctl_skill_md.
 */
__asm__(
    ".section .rodata\n"
    ".balign 16\n"
    ".global cctl_skill_md\n"
    "cctl_skill_md:\n"
    ".incbin \"SKILL.md\"\n"
    ".global cctl_skill_md_end\n"
    "cctl_skill_md_end:\n"
    ".previous\n"
);

extern const unsigned char cctl_skill_md[];
extern const unsigned char cctl_skill_md_end[];
