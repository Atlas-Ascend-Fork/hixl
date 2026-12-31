# HIXL Documentation Specification

> **Applicable Scope**: This specification applies to version-controlled Markdown documents in the HIXL repository, including the Chinese and English documents under `docs/`, `README*.md` in the root directory and subdirectories, description documents under `examples/` and `benchmarks/`, description documents in `scripts/` and `src/`, and documentation comments for users and developers. For log output specifications, see [Logging Specification](log_specification.md); for secure coding rules, see [cpp-secure.md](cpp-secure.md) and other specifications.

## Specification Description

This specification is based on the CANN community [Document Writing Specifications](https://gitcode.com/cann/community/blob/master/contributor/docs/document_writing_specs.md), refers to the check rules of [cannbot-skills docs-common-review](https://gitcode.com/cann/cannbot-skills/tree/master/infra/docs-common-review), and adds incremental requirements tailored to the current state of the HIXL repository, covering applicable scope, severity levels, Chinese-English synchronization, external API documentation consistency, and change linkage. Content already specified in the community specification is not repeated; the "HIXL supplements/adjustments" explicitly marked in this document take precedence over the community specification, and everything else follows the community specification.

**Content explicitly supplemented or adjusted by HIXL**:

- Applicable scope and document classification, and the lightweight check boundary for internal agent instruction files (1.1, 1.4).
- Severity mapping and report grading (1.3).
- Principles for handling existing and incremental content (1.4).
- Completeness of tables and definition lists item by item (2.3, migrated from original rule 2.1).
- Chinese-English synchronization and navigation (4.1), external documentation wording and positioning (4.2), external API documentation and header file comments (4.3), product models and product tags (4.4), consistency of README/examples/scripts with code (4.5), and change linkage (4.6).
- Judgment boundaries such as evidence requirements for code examples, not exposing internal implementation in external documentation, and exemption for privacy example addresses (3.2, 3.4, 4.2, 4.3).

## Rule List

| Rule No. | Rule Name | Category | Severity | Check Method |
|---------|---------|------|---------|---------|
| 1.1 | Applicable scope and document classification | General | — | Process |
| 1.2 | Community specification as baseline and HIXL increments | General | — | Manual |
| 1.3 | Severity levels, report grading, and judgment principles | General | — | Process |
| 1.4 | Principles for handling existing and incremental content | General | — | Process+AI |
| 2.1 | Complete document structure and sections | Structure | High/Medium/Low | Auto+AI |
| 2.2 | Headings and hierarchy | Structure | Medium/Low | Auto+AI |
| 2.3 | Complete tables and definition lists item by item | Structure | Medium | Auto+AI |
| 2.4 | Lists, paragraphs, and blockquotes | Structure | Medium/Low | Auto+AI |
| 2.5 | Code blocks and inline code | Structure | Medium/Low | Auto+AI |
| 2.6 | Validity of links, anchors, and resources | Links | High/Low | Auto+AI |
| 2.7 | File and image naming | Naming | Low | Auto |
| 2.8 | Punctuation and Chinese-English mixed typesetting | Typography | High/Medium/Low | Auto+AI |
| 2.9 | Spacing and unit typesetting | Typography | Medium/Low | Auto+AI |
| 2.10 | Terminology and abbreviations | Language | Medium/Low | Auto+AI |
| 2.11 | Typos, repeated characters, and spelling | Language | High/Medium/Low | Auto+AI |
| 2.12 | Content consistency, citations, and numbering | Content | High/Medium/Low | AI+Manual |
| 2.13 | Content readability and redundancy | Content | Low | AI |
| 2.14 | Consistency of document outline and writing style | Content | Low | AI |
| 3.1 | Sensitive words and internal classification markings | Compliance | High/Medium/Low | Auto+AI |
| 3.2 | Privacy information protection | Compliance | High/Fatal | Auto+AI+Manual |
| 3.3 | Citation and copyright specifications | Compliance | Medium/Low | AI+Manual |
| 3.4 | Correctness and readability of code examples | Quality/Compliance | High/Medium/Low | AI+Manual |
| 4.1 | Chinese-English document synchronization and navigation | HIXL-Specific | High/Medium | Auto+AI |
| 4.2 | External documentation wording and positioning | HIXL-Specific | High/Medium/Low | AI+Manual |
| 4.3 | External API documentation and header file comments | HIXL-Specific | High/Medium/Low | AI+Manual |
| 4.4 | Product models and product tags | HIXL-Specific | High/Medium/Low | Auto+AI |
| 4.5 | Consistency of README, examples, and script descriptions with code | HIXL-Specific | High/Medium/Low | Auto+AI+Manual |
| 4.6 | Document change linkage synchronization | HIXL-Specific | High/Medium | Process+AI |

**Severity levels**:

- **Fatal**: Leaks real keys, passwords, personal privacy, or undisclosed sensitive information, potentially causing security or compliance incidents.
- **High**: Causes users to be unable to use the product or to misuse it, contradicts the implementation or product facts, lacks key information, or causes internal broken links or navigation failure.
- **Medium**: Affects structural completeness, consistency, and maintainability, but usually does not directly cause usage failures.
- **Low**: Suggestions for improving typography, wording, naming, or style; does not block merging.

HIXL code review severity mapping: Fatal → Critical, High → High, Medium → Medium, Low → Low. The "High/Medium/Low" levels in the community specification correspond to "High/Medium/Low" in this specification respectively; when an individual rule is adjusted to a different level for HIXL, the level in this specification's rule table prevails.

**Check methods**:

- **Auto**: Can be directly determined by deterministic scripts or existing repository tools (such as pre-commit and codespell), or checked item by item according to rules on paths, links, tags, numbering, and naming.
- **AI**: Requires judgment with contextual semantics; conclusions must be accompanied by evidence.
- **Manual**: Requires comparison against source code, runtime environment, or product materials, or confirmation by the specification owner.
- **Combined** (such as "Auto+AI"): Perform deterministic checks first, then have AI or manual review verify semantics and boundaries.

> **Note**: HIXL currently only has a few documentation checks built in, such as codespell, and has not yet integrated the full set of community docs-common-review scripts; this specification does not require adding a new toolchain this time. Unautomated check items are performed by developers' self-checks, AI review, and manual review according to this specification. When the repository has community tools or new tools are integrated later, their rules and results may be referenced, but issue grading and judgment boundaries are governed by this specification.

## 1. General Principles

### 1.1 Applicable scope and document classification

**Applicable scope**:

- Version-controlled Markdown documents:
  - External/development documents: all Chinese and English documents under `docs/`, root `README.md` and `README_en.md`, `README*.md` under `examples/` and `benchmarks/`, description documents in `scripts/` and `src/`, `CONTRIBUTING*`, `SECURITY*`, etc.
  - Internal agent instruction files: `AGENTS.md`, `CLAUDE.md`, and description documents under `.agents/**`.
- Documentation comments: comments in public headers under `include/` follow 4.3; other description comments for users and developers may refer to the corresponding clauses of this specification.
- During code review, the check scope is the `.md` files changed in the current PR/commit, as well as navigation files, Chinese-English counterpart documents, indexes, and cross-references affected by the changes; full checks may be performed before release or according to team plans.
- Not checked: uncontrolled files such as `build_out/`, `build_test/`, third-party dependencies, auto-generated artifacts, and `__pycache__`, as well as documents explicitly marked as auto-generated.
- Log content and log macro usage rules are not within the scope of this specification and follow the [Logging Specification](log_specification.md); however, when log examples serve as documentation code examples, they must still meet the readability and correctness requirements of 3.4.

**Document classification and check scope**:

| Document Type | Scope | Check Requirements |
|---------|------|---------|
| External/development documents | `docs/zh/**`, `docs/en/**`, root `README*.md`, `examples/**/README*.md`, `benchmarks/**/README*.md`, etc. | All of this specification applies; `docs/zh/design/**` may describe internal design, but must comply with 3.1, 3.2, 3.4, and the content accuracy requirements of 2.12 |
| Internal agent instruction files | `AGENTS.md`, `CLAUDE.md`, `.agents/**` | Chinese-English synchronization, product models/tags, heading numbering, and typography spacing rules are not mandatory; instructions must still be clear and usable, with valid paths, commands, and links, no typos, no sensitive or private information, and correct code examples (checked per the basic items of 3.2, 3.4, and 4.5) |
| Auto-generated/third-party content | Generated artifacts, third-party directories, build artifacts | Not included in this specification's checks |

**Check requirements**:

- In code development and code review, whenever new or modified code involves log output or documentation content, it must be scanned against both the [Logging Specification](log_specification.md) and this specification; do not check only logs while ignoring documentation, or only documentation while ignoring logs.
- Documentation review conclusions must give the file path, line number or section location, and original text or comparative evidence; content that cannot be verified must be marked "To be confirmed", and assertions must not be made from memory.

### 1.2 Community specification as baseline and HIXL increments

- Basic rules for document structure, table of contents, file and image naming, headings, font styles, images, code blocks, lists, blockquotes, links, anchors, HTML, tables, formulas, language style, terminology, spacing, punctuation, units, typos, and content compliance are based on the CANN community [Document Writing Specifications](https://gitcode.com/cann/community/blob/master/contributor/docs/document_writing_specs.md) and the check rules of [cannbot-skills docs-common-review](https://gitcode.com/cann/cannbot-skills/tree/master/infra/docs-common-review). Content already covered by the community specification is referenced and followed directly and is not repeated in this specification.
- This document only supplements incremental rules not covered by the community specification or requiring adjustment for HIXL, and explicitly marks "HIXL supplement/adjustment" at the beginning of the document and in the corresponding items.
- When the community specification and this specification conflict, the HIXL supplement/adjustment clauses explicitly marked in this specification prevail; where not explicitly marked, the community specification applies. When neither is clear or evidence is insufficient, handle conservatively according to the principles of "no false positives, explainable, verifiable".

### 1.3 Severity levels, report grading, and judgment principles

**Judgment principles**:

- Report only issues that affect technical correctness, understandability, searchability, maintainability, or compliance; do not report purely personal preferences or unfounded style suggestions.
- When the same issue hits multiple rules, classify it under the most specific rule to avoid duplicate counting; cross-specification issues are handled according to the division of labor in [5.1](#51-logging-and-documentation-specifications-checked-in-parallel).
- Code identifiers, function names, commands, paths, configuration items, URLs, version numbers, struct strings, mathematical expressions, etc. are kept literally and are not subject to natural-language typesetting or terminology rules.
- Semantic issues must provide evidence: the original document text, the compared source code/specification/same-batch document location, or reproducible run results; do not report when evidence is missing or cannot be verified, or mark "To be confirmed" for manual confirmation.
- For uncertain rule boundaries or context, prefer not to report to avoid false positives; exceptions are definite serious issues such as privacy, security, and broken links.

**Report requirements**:

| Severity | Review Level | Handling Requirement | Typical Scenario |
|---------|---------|---------|---------|
| Fatal | Critical | Must fix; blocks merging | Leakage of real keys, passwords, personal privacy, or undisclosed sensitive information |
| High | High | Must fix | Broken links/missing resources, wrong key commands or API descriptions, missing key information between Chinese and English, contradiction between documentation and source code, leakage of internal implementation or sensitive information |
| Medium | Medium | Fix in this change or within a deadline | Missing structure or sections, empty table cells, mixed punctuation, wrong units, incomplete API sections, missing example descriptions |
| Low | Low | Recommended to fix; does not block | Spacing style, sentence-ending punctuation, redundancy, readability, heading numbering, naming style, table/figure numbering, etc. |

**Other requirements**:

- Documentation specification issues are graded according to the table above and mapped to review report severities; the same issue must not be reported under both the logging specification and this specification.
- When a documentation review finds "High" or above issues, `/lgtm` or an equivalent unconditional merge conclusion must not be given.
- Issues determinable by automated tools directly cite tool evidence; AI judgments must state the basis and must not give only a conclusion.

### 1.4 Principles for handling existing and incremental content

- **New documents and new sections** must strictly follow this specification.
- **When modifying existing documents**, the paragraphs, tables, lists, links, and examples added or changed this time must comply with this specification; conflicting typography styles must not be mixed within the same paragraph; do not perform full re-layout, batch file renaming, batch spacing changes, or batch punctuation changes unrelated to the current requirement.
- **Existing issues** are in principle fixed only in lines or sections touched this time or in special projects arranged by the team; during review, report only issues introduced or touched by the current change. For serious security, privacy, broken link, or obvious error issues, they may be reported and marked "existing issue", but not all existing issues are required to be fixed in the same PR.
- If fixing existing issues would cause a huge unrelated diff, narrow the modification scope or explain the reason in the PR description; do not introduce a large number of unreviewable changes on the grounds of "incidental formatting".
- New documents and new specification documents should serve as positive examples of the new rules and must not violate this specification themselves; any self-violations found should be corrected first. Code blocks or inline text labeled as "Incorrect example" are only used to demonstrate counterexamples and are not considered violations; the "Correct example" given under the same rule must comply with the specification.

## 2. Writing and Typesetting Specifications

### 2.1 Complete document structure and sections

**Rule requirements**:

- Each document should have one and only one H1 heading, followed by a blank line before the body.
- Documents should contain sections matching the document type; common sections include: overview/introduction, directory structure, prerequisites and environment preparation, build/install/usage steps, examples, constraints and notes, references/FAQ, contribution guide, and license. Tailor according to the document type; not every document needs all of them, but key sections required for users to complete the target task must not be missing.
- Root `README.md` and `README_en.md` should include: project introduction, directory structure, build and test commands, example entry points, documentation entry points, contribution guide, license, and support information (tailored to the repository's current state).
- Each example or benchmark directory under `examples/` and `benchmarks/` should contain a description document covering purpose, dependencies and environment prerequisites, build/run methods, parameter descriptions, expected results, and FAQs (see 4.5 for details).
- Empty sections must not exist: a heading with no body (only subheadings do not count as body; code blocks, tables, and valid lists count as body; HTML comments do not count as body).
- Do not leave "to be developed", "to be improved", "TODO", "TBD", or unexplained placeholders; placeholder hints in templates should be replaced with real content or explicitly stated as templates to be filled.
- Section order should generally follow the logic of "overview → prerequisites → operations → examples → constraints → references" for easy reading and searching.

**Incorrect example**:

```markdown
## Description

<!-- Temporary placeholder -->
```

**Correct example**:

```markdown
## Description

This section describes the HIXL initialization flow and prerequisites. For complete parameters, see [API Documentation](../../api/cpp/HIXL-interface.md).
```

**Judgment points**: Missing sections but the API is still understandable → Medium; missing key sections that prevent users from completing operations → High; optional sections or structure optimization suggestions → Low. Empty sections or leftover incomplete content → Medium.

### 2.2 Headings and hierarchy

**Rule requirements**:

- Headings use Atx syntax (`#`), with exactly one space after `#`; blank lines before and after headings.
- Heading levels increase step by step without skipping (for example, H4 must not directly follow H2); at most 4 heading levels (H1–H4).
- Headings must not end with punctuation such as periods, question marks, exclamation marks, or colons; headings should be concise and accurate, avoiding special characters and meaningless symbols.
- Technical documentation headings must not use emoji; existing emoji in the root README brand area are retained as existing content, and new technical sections must not use them.
- Headings must match the body content, not be overly broad or off-topic; operation headings use verb-object structures (such as "Install dependencies" and "Build HIXL"), and concept headings use noun phrases.
- Bold text such as `**Feature Description**` or `**Parameter Description**` that serves as section structure should be changed to real headings.
- **HIXL adjustment**: Sections used to identify specification numbers (such as `1.1` and `2.1` in this document, and similar sections in the coding_standards specifications) may retain numeric numbering; other new documents and new sections must not hand-write numbers such as "一、", "1.", or "1.1", and hierarchy is expressed by Markdown headings. Existing numbering in existing documents is not batch-modified.
- Heading style should be consistent within the same document; headings must not use internal symbols or undisclosed information that conflict with the body (4.2).

**Incorrect example**:

```markdown
## 1. Installation

#### Configure the environment
```

**Correct example**:

```markdown
## Installation

### Configure the environment
```

**Judgment points**: Heading level jumps, missing space, trailing punctuation, multiple H1s in one document → Medium; heading style, emoji, numbering suggestions → Low; heading errors causing navigation or anchor failure are handled per 2.6.

### 2.3 Complete tables and definition lists item by item

> This rule is migrated and refined from the original "Documentation Specification" rule 2.1, retaining the original rule number mapping.

**Applicable scope**: Definition-type or comparison-type tables and definition lists such as parameter tables, configuration item tables, API/interface comparison tables, error code tables, product support tables, glossary tables, and comparison tables. Ordinary parallel enumeration lists (such as a plain file list) do not require an explanation for every item.

**Table requirements**:

- Use standard Markdown tables with a header row and separator row; no more than 9 columns.
- Every row and column in a table must have content; blank cells must not appear; when there is truly no content, fill in `—` uniformly.
- For hierarchical parameter tables, the first column of child items uses the `↳` prefix or repeats the parent item name; the first column of hierarchical child rows must not be left blank. Example: `| ↳ pp_size | ... |`.
- Tables should have a table title or explanatory text before them (such as "Table 1: Parameter Description"), and the title must match the content; table title numbering must be continuous within the same document (2.12).
- Sentence-ending punctuation style must be consistent within the same column: phrase columns have no sentence-ending punctuation, and complete-sentence columns end with a period (2.8).
- For long cell content, `<br>` may be used for line breaks, but usage must be consistent within the same table; HTML tables must not be mixed with Markdown syntax (2.5, 2.8).
- Parameter names, types, default values, units, value ranges, and names must be consistent across tables, lists, and body text.
- Headers should include necessary fields: parameter/configuration tables usually include parameter name, type, description, default value/value range, and unit; interface/comparison tables are tailored by type but must not omit fields that affect understanding.

**Definition list requirements**:

- Each item (parameter name, configuration item, term, interface name, error code, etc.) must have a corresponding description; names without explanations are not allowed.
- Multi-level parameters are expressed with indented sub-items; sub-item descriptions should clearly indicate their parent item.
- Units, default values, value ranges, and names in lists must be consistent with tables and source code/configuration.

**Positive example**:

| Configuration Item | Type | Description | Default Value | Value Range |
|-------|------|------|-------|---------|
| `roce_config.retry_cnt` | Number or decimal digit string | RDMA retransmission count limit | `7` | `[1, 7]` |
| `roce_config.timeout` | Number or decimal digit string | RDMA retransmission timeout exponent | `20` | `[5, 20]` |
| `comm_resource_config.max_active_channels` | Number | Number of concurrently active device transfer channels in CS scenarios | `128` | `[1, 8192]` |

**Negative example**:

| Parameter Name | Type | Description | Default Value |
|-------|------|------|-------|
| | `pp_size` | Pipeline parallelism degree on the Prefill side | `1` |

**Judgment points**: Blank cells, missing first column in hierarchical child rows, definition list items without descriptions, inconsistency of parameters across tables → Medium; ordinary parallel enumerations or directory tree blank placeholders are not subject to this rule.

### 2.4 Lists, paragraphs, and blockquotes

**Rule requirements**:

- Ordered lists are used for steps with a sequence; unordered lists are used for parallel items; markers must be consistent within the same list (`-` or `*`, `1.` or `1)`).
- Nested list indentation uses 2 or 4 spaces, consistent within the same document; tabs are not used.
- Blank lines before and after lists; list item content style is consistent (all phrases or all complete sentences); continuation lines of longer list items align with the first line's body text.
- Operation steps should be executable, containing clear operation objects, commands, or expected results; do not cram multiple unrelated operations into the same list item.
- Each paragraph should express one topic, with blank lines between paragraphs; avoid overly long paragraphs and split them if necessary; Chinese-English mixed typesetting follows 2.8 and 2.9.
- Blockquotes are used for notes, cautions, warnings, and other prompt information. HIXL uses `> **Note**:`, `> **Caution**:`, and `> **Warning**:`, or the community `[!NOTE]`, `[!CAUTION]`, and `[!WARNING]`, but semantic correspondence must be satisfied:
  - Note (NOTE): supplementary information, background, or tips that do not affect core conclusions.
  - Caution (CAUTION): recoverable exceptions or risks that may fail and require user attention.
  - Warning (WARNING): serious risks that may cause personal injury, equipment damage, or data loss.
- "Note" must not be used to carry dangerous warnings; blockquotes may contain lists and inline code, but nested tables or large code blocks are not recommended; consecutive quote lines use `>` and retain internal blank lines; blank lines before and after blockquotes.

**Incorrect example**:

> **Note**: Performing this operation powers off the device and may cause data loss. Proceed with caution.

**Correct example**:

> **Warning**: Performing this operation powers off the device and may cause data loss. Proceed with caution.

**Judgment points**: List markers/indentation/blank lines, blockquote semantic mismatch, non-executable steps → Medium; minor style issues → Low.

### 2.5 Code blocks and inline code

**Rule requirements**:

- Inline code is wrapped in a pair of backticks and used only for code identifiers, function/class/macro names, commands, paths, file names, configuration items, environment variables, API names, literals, and expressions; not for ordinary emphasis.
- Inline code content is kept as-is and must not mix Chinese punctuation or full-width characters (unless it is a string literal); error/log text quoted verbatim is kept literally.
- Block code uses three backticks with a language tag (such as `bash`, `sh`, `cpp`, `python`, `yaml`, `json`, `text`, `output`, `diff`, `mermaid`, etc.); blank lines before and after code blocks.
- Command examples must include necessary prerequisite steps, paths, and parameters and be copy-paste executable; input and output should be distinguished and labeled (such as `# Output:` or a separate `text`/`output` code block).
- Line width inside code blocks must not exceed 120 columns (may be relaxed when long paths, original error text, generated text, etc. really need to be preserved, but lines should be split where possible); no trailing spaces; indentation consistent with the language style, no mixing tabs and spaces.
- Examples should include necessary `#include`, import, initialization, resource release, and error handling; do not give only non-runnable fragments; when it is truly a fragment, clearly mark the omitted parts and prerequisites.
- Code comments should be accurate and concise, in the same language as the document, not contradicting the code, with no leftover `TODO` or unfinished logic.
- Code examples exceeding 40 lines should have key section descriptions or comments; examples should have purpose descriptions and expected results before and after.
- Real keys, passwords, tokens, personal paths, intranet addresses, or sensitive information must not be written in examples (3.2).
- `mermaid` code blocks must be syntactically correct and renderable, with clear nodes and text; product material color/font specifications are not mandatory (design documents prioritize accuracy, clarity, and consistency).

**Incorrect example**:

```bash
./build.sh
```

**Correct example**:

```bash
# Build HIXL and examples; output is in build_out/
bash build.sh --examples
```

**Judgment points**: Missing language tag, non-executable commands, examples containing sensitive information, inconsistency between examples and source code → Medium (key command errors are graded High per 4.5); line width, whitespace, comment style → Low.

### 2.6 Validity of links, anchors, and resources

**Rule requirements**:

- Links within documents use relative paths (relative to the current document's location); target files must exist and path case and file names must match exactly; links to non-existent files or directories are prohibited.
- Local absolute paths (such as `/home/user/...`, `C:\...`), `file://`, `localhost`, `127.0.0.1`, intranet domains, or internal system addresses must not be used as document links; cross-repository or external resources use publicly accessible HTTPS absolute URLs; references to documents in this repository use relative links, not absolute URLs pointing to this repository.
- External links should point to official, stable, publicly accessible pages, avoiding temporary links, login-required pages, or obviously invalid addresses; when offline or unable to verify access, mark "To be confirmed" and do not judge broken links by guesswork.
- Link text should accurately describe the target, avoiding vague text such as "click here" or "details"; link text in directories/indexes should match the target document's H1 heading.
- Bare URLs should be changed to Markdown links `[link text](URL)`, unless the URL is explicitly used as example output or text to copy.
- When referencing headings within a document, use anchor links; GitHub anchor rules are lowercase heading text, spaces to `-`, removal of most punctuation, or use an explicit `<a id="..."></a>`; explicit `id` values are unique within a document.
- In-text references (such as "as shown in Figure 2", "see Table 3", "Chapter 2") must have existing targets, with consistent type, number, and direction; cross-document references use relative links rather than bare anchors; table and figure numbering is continuous within a single document (2.12).
- Images and attachments use relative paths and files must exist; images are stored in a `figures/` directory alongside the document or in an existing repository resource directory; prefer PNG, JPG, SVG, or Mermaid; images must have alt text (`![Image description](path)`), and purely decorative logos should also state their purpose; screenshots should retain only the core area, be clear and reproducible, and contain no sensitive or private information.
- Images and attachments in Chinese and English documents should correspond one-to-one or clearly state differences (4.1); in repositories using Git LFS, binary images are managed via LFS as required by the repository.
- When documents are added, moved, renamed, or deleted, synchronously update all references and navigation (4.6).

**Incorrect example**:

```markdown
For details, see [here](/home/user/hixl/docs/zh/api/README.md).
```

**Correct example**:

```markdown
For details, see [C++ API Documentation](../../api/cpp/README.md).
```

**Judgment points**: Internal broken links, missing images/attachments, non-existent anchors, incorrect Chinese-English links, navigation failure → High; unclear link text, bare URLs, non-standard image naming/paths → Low; when external links cannot be verified, mark "To be confirmed" and do not falsely report.

### 2.7 File and image naming

**Rule requirements**:

- Markdown document file names use English letters, numbers, `-`, and `_`, and may retain the repository's existing case conventions (such as `HIXL-interface.md`, `LLM-DataDist-*`, `deprecated_*`, and `snake_case`); Chinese characters, spaces, or other special characters must not be used; length must not exceed 70 characters (recommended no more than 50, excluding the extension).
- Documents in the same directory must not have duplicate names differing only in extension or case; `README.md` and `README_en.md` naming is fixed; new files must not use temporary or vague names such as `new`, `final`, `temp`, `copy`, or `test`.
- Document extension is `.md`; images use `.png`, `.jpg`, `.jpeg`, `.svg`; Mermaid uses `.mmd` or embedded `mermaid` code blocks; draw.io diagrams use `*.drawio.svg` and include an editable copy (if the repository has adopted this); PlantUML uses `.puml`.
- Image file names use English letters, numbers, `-`, and `_`, without Chinese characters, spaces, or special characters; pure numeric or timestamp naming is prohibited; new images use semantic names (such as `architecture-overview.png` and `init-flow.png`); length must not exceed 70 characters; multiple images may be distinguished by sequence numbers or semantics.
- Images are placed in a `figures/` directory alongside the document or an existing repository resource directory, with paths relative to the document; image naming and reference locations in Chinese-English counterpart documents are consistent (4.1).
- New documents should be placed in directories matching the document type (`api/`, `guide/`, `manual/`, `design/`, `contributions/`, etc.); adding, deleting, or renaming documents must synchronously update navigation and indexes (4.1, 4.6).

**Judgment points**: New file/image naming, temporary names, image semantic naming suggestions → Low; broken links or navigation failures caused by naming or moving are graded High per 2.6/4.1; existing non-compliant names are not batch-modified.

### 2.8 Punctuation and Chinese-English mixed typesetting

**Rule requirements**:

- Chinese body text uses Chinese full-width punctuation (`，`, `。`, `；`, `：`, `！`, `？`, `、`, `（）`, `【】`, `《》`, `“”`, `‘’`); English sentences, words, and phrases use half-width punctuation and follow English spacing conventions (one space after commas, periods, semicolons, and colons).
- Chinese and English punctuation must not be mixed: Chinese sentences must not use half-width `,`, `;`, `:`, `(`, `)`, `!`, `?` to express Chinese punctuation; English content must not use Chinese punctuation. Code, URLs, paths, commands, mathematical expressions, and struct strings (such as version number `1.2.3`, range `(0, 100)`, shape `(2, 3, 4)`) use half-width symbols according to their own syntax and are not considered mixed.
- Numbers and letters use half-width characters; full-width digits (such as `１０`) or full-width letters (such as `Ａ`) must not be used in ordinary text; `_` in code identifiers must not be written as full-width `＿`; English content must not use full-width `——` instead of `--` or `-` (the dash `——` may be used in Chinese explanations).
- Paired punctuation must be complete: quotation marks, parentheses, and title marks appear in pairs; symbols inside inline code, URLs, commands, and code blocks are kept as-is and are not subject to pair checks; range symbols such as `[3, 6)` and half-parenthesis numbering (such as `1)`) are kept as-is.
- Consecutive repeated or redundant punctuation must not be used: `！！`, `？？`, `，，`, `。。`, etc.; ellipses use `…` or `……`, not `......`; code tokens, plus/minus signs, parenthesized data (such as `(-1)`), version ranges, etc. are exempt as literals.
- Chinese sentences must not use periods to incorrectly split parallel components or semantics; a single sentence exceeding 60 Chinese characters without a pause mark should be split or punctuated.
- Phrases at the end of list items, table cells, and blockquotes have no sentence-ending punctuation; complete sentences end with a period; punctuation style is consistent within the same list or column; semicolon separation with a period on the last item is acceptable.
- Headings have no trailing punctuation (2.2); exclamation marks are used only in warning contexts that may cause serious personal, equipment, or data safety issues; other scenarios use a declarative tone.
- Punctuation in code blocks, URLs, and markup syntax is not checked by natural-language rules; Chinese code comments are checked by Chinese punctuation rules.

**Incorrect example**:

```text
Supports HIXL，HCCL. Does not support RDMA（RoCE must be enabled）
```

**Correct example**:

```text
Supports HIXL and HCCL, and does not support RDMA (RoCE must be enabled).
```

**Judgment points**: Consecutive repeated/redundant punctuation → High; mixed Chinese-English punctuation, misuse of struct strings, full-width digits/letters, incomplete paired punctuation → Medium; sentence-ending punctuation, exclamation marks, sentence splitting, quotation style → Low. If punctuation issues cause errors in commands, paths, APIs, or parameters, escalate to High per the corresponding rule.

### 2.9 Spacing and unit typesetting

**Rule requirements**:

- Do not add spaces between Chinese and English, Chinese and numbers, or values and units (for example, write `10ms` and `8GB/s` without spaces between the value and unit).
- Keep normal spaces between English words; keep one space after English punctuation; add spaces around mathematical relation symbols and operators (`=`, `~`, `<`, `>`, `≥`, `≤`, `±`, etc.) (such as `x >= 1`); code, URLs, paths, version constraints (such as `>=9.2.0`), percent signs (`50%`), and shortcut keys (`Ctrl+S`) follow their literal writing and do not add spaces internally.
- Do not add spaces before or after Chinese punctuation; do not add spaces before English punctuation (retain necessary spaces between Chinese and English punctuation according to semantics); trailing spaces and consecutive redundant spaces are prohibited, and mixing tabs and spaces is prohibited (code block indentation follows language specifications).
- **HIXL supplementary exception**: When inline code or link text is adjacent to Chinese, one half-width space may be retained to distinguish semantics (such as retaining the space between `Run` and `bash build.sh`); this is not considered a redundant space. Spaces inside official product/model names are retained as officially written (such as `Ascend 950PR&950DT`); structural spaces after heading/section numbers and list markers are not subject to this rule.
- Units use SI symbols or industry-standard units, with standardized case: `B`, `KB`, `MB`, `GB`, `TB`, `ms`, `us`, `ns`, `s`, `Hz`, `GHz`, `MB/s`, `GB/s`, `°C`, `%`, etc.; abbreviated units do not take a plural `-s` (do not write `MBs` or `GBs`); do not invent units, and do not mix Chinese and English units (such as `10米m`, `10度mm`, or `10秒s`).
- The same measurement in the same document keeps consistent units; when decimal/binary conversion is involved (such as `GB` and `GiB`), explain it clearly; do not add spaces between values and units (`10ms`, `8GB`).
- Table headers and parameter descriptions should indicate units, such as `Timeout (ms)` and `Memory Size (GB)`; units in incorrect/correct examples must also follow this rule.
- Spaces and units in code blocks, URLs, paths, formulas, and product names are retained literally.
- **HIXL adjustment**: New documents and new sections follow the "no spaces" rule above; when modifying existing documents, if the paragraph consistently uses the existing style of adding spaces between Chinese and English, the same style may be kept within the paragraph, but the two styles must not be mixed within the same paragraph; do not batch re-layout existing documents because of this rule.

**Incorrect example**:

```text
The timeout is 10 ms, the memory size is 8 GB, and there are 3 steps in total.
```

**Correct example**:

```text
The timeout is 10ms, the memory size is 8GB, and there are 3 steps in total.
```

**Judgment points**: Unit errors, magnitude errors, and missing necessary units that make the meaning unclear → Medium; spacing, mixing spaces and tabs, unit case, and inconsistent style within a sentence → Low; when command or parameter parsing errors are caused, escalate per the corresponding rule.

### 2.10 Terminology and abbreviations

**Rule requirements**:

- Use standard terminology from the industry, the CANN terminology list, and existing HIXL documentation; keep official case and spelling for product, component, protocol, and interface names, such as `HIXL`, `LLM-DataDist`, `HIXL_CS`, `ADXL`, `HCCS`, `RDMA`, `RoCE`, `CANN`, `Ascend`, `HCCL`, `ACL`, `FabricMem`, and `KV Cache`; do not write `Hixl`, `Hccs`, `LLM-Datadist`, etc.
- For non-common abbreviations, give the full name or explanation on first occurrence, such as `HIXL (Huawei Xfer Library)` and `CANN (Compute Architecture for Neural Networks)`; subsequent occurrences in the same document may use the abbreviation directly. Common abbreviations such as API, URL, CPU, GPU, and HTTP may be left unexpanded by convention.
- Do not invent abbreviations, internal code names, or mixed Chinese-English abbreviations; use the same name for the same concept throughout the document, and different names must be clearly distinguished and explained on first occurrence.
- Code identifiers, function names, commands, configuration items, environment variables, API names, and paths keep their source spelling and are marked with inline code; they are not rewritten by natural-language terminology rules.
- English terms in Chinese documents and terms in code comments also follow this rule; when citing external materials, retain the original terms and provide a Chinese explanation if necessary.
- Terms not in the terminology list but reasonably written, industry-common, and clear in context are not reported; report only definite misspellings, case errors, inconsistencies, or invented words.
- Product material terminology follows the Ascend terminology list and community comterms first; if the terminology list is inaccessible, do not report merely because a term is "not included".

**Incorrect example**:

```text
Use the Hixl API for RDMA transfer and call the LLM-Datadist module.
```

**Correct example**:

```text
Use the HIXL API for RDMA transfer and call the LLM-DataDist module.
```

**Judgment points**: Terminology errors, inconsistencies, or missing first-occurrence explanations that hinder understanding → Medium; common abbreviations not expanded or minor inconsistencies → Low; API/configuration item names inconsistent with source code are graded High per 4.3/4.5.

### 2.11 Typos, repeated characters, and spelling

**Rule requirements**:

- Check Chinese typos, including visually similar characters, homophones, missing characters, extra characters, and word order errors, covering body text, headings, tables, lists, figure captions, blockquotes, and Chinese code comments.
- Check consecutive repeated characters or words (such as "的的", "进行行", and "the the"); reduplicated words (such as "慢慢" and "常常"), proper nouns, and fixed collocations are not treated as repetitions.
- Check English spelling using tools such as codespell, and maintain an HIXL proper-noun allowlist (such as `HIXL`, `HIXL_Engine`, `LLM-DataDist`, `ADXL`, and `HIXL_CS`) to avoid false positives on proper nouns, technical abbreviations, and code identifiers.
- Code identifiers, function names, commands, paths, URLs, protocol names, product names, and original error/log text are kept literally and are not corrected against a natural-language dictionary; typos in Chinese code comments should still be reported.
- When reporting a typo, give the original text, the correct spelling, and the basis for judgment; when uncertain, mark "To be confirmed" and do not modify by guesswork.
- When the same typo appears multiple times in a document, list it at its first occurrence and note the other occurrences to avoid duplicate reporting and flooding.
- For English misspelling examples intentionally kept in a document to demonstrate errors, add a `<!-- codespell:ignore -->` comment at the end of the line to avoid false positives from codespell.

**Incorrect example**:

`Before calling the interface, you need to initialze the resources, and then perform the the data transmission.` <!-- codespell:ignore -->

**Correct example**:

`Before calling the interface, you need to initialize the resources, and then perform the data transmission.`

**Judgment points**: Chinese typos and repeated characters/words → Medium; English spelling errors → Low; typos appearing in key information such as API names, headings, commands, and version numbers that affect use → High. Proper nouns, code identifiers, commands, and URLs are not treated as typos.

### 2.12 Content consistency, citations, and numbering

**Rule requirements**:

- Terminology, concepts, parameter names, units, default values, value ranges, names, and process steps must be consistent within the same document; the same value or constraint must not contradict across body text, tables, lists, examples, and figure captions.
- Tables, lists, body text, code examples, and figures should corroborate each other; when descriptions are inconsistent with figures/tables, they must be corrected.
- When citing, paraphrasing, or referencing others' content or specifications, indicate the source and provide an accessible link; citation format follows 3.3; do not pass off others' content as original.
- In-text references ("as shown in Figure 2", "see Table 3", "Chapter 2") must have existing targets, with consistent type, number, and direction; cross-document references must use valid links (2.6).
- Table and figure numbering increases continuously within a single document (Table 1, Table 2, ...; Figure 1, Figure 2, ...); caption numbers must be consistent with body text references; table captions are recommended above tables, and figure captions are recommended below figures, kept consistent within the same document; captions should accurately describe the content.
- Mathematical formulas use LaTeX: inline formulas use `$...$`, and block formulas use `$$` on separate lines and in pairs; do not use HTML/MathML or plain text to describe mathematical formulas (HTML superscripts/subscripts may be used for non-mathematical purposes such as footnotes and trademarks).
- Documentation must be consistent with source code, headers, configuration defaults, error codes, product support scope, and script behavior; when judging such consistency, provide evidence from both sides (document location + source code/configuration file location) or reproducible results; when unable to confirm, mark "To be confirmed".
- Distinguish context when judging consistency: differences between product models and versions are allowed, but conditions must be clearly qualified; do not report inconsistency merely because of different wording order or phrasing.

**Incorrect example**:

```markdown
The default timeout is 30s (the parameter table lists a default of 60s).
```

**Correct example**:

```markdown
The configuration item `comm_resource_config.max_active_channels` defaults to `128` and accepts values in `[1, 8192]`.
```

**Judgment points**: Factual contradictions, wrong API prototypes/parameters/default values/error codes/constraints, contradictions between source code and documentation → High; citation numbering, table/figure numbering, wrong reference targets, or non-standard citation format → Medium; wording inconsistencies that do not affect understanding → Low.

### 2.13 Content readability and redundancy

**Rule requirements**:

- Expressions should be professional, objective, concise, accurate, and unambiguous; avoid grammatically incorrect, illogical, or ambiguous sentences.
- Avoid colloquial, emotional, or promotional expressions (such as "very easy to use", "super powerful", and "one-click solution"), and do not use an internal tone (such as "we" or "developers").
- Avoid redundancy: when the same explanation appears repeatedly in the same document, or large sections highly duplicate existing content (duplication ratio of similar content reaches 80% or more, cross-section duplication reaches 70% or more, or more than 80 consecutive identical characters), merge, condense, or replace with references; summaries, comparisons, and context hints with a clear purpose are not considered redundant.
- Split long sentences into short ones; focus each paragraph on one topic; step descriptions use imperative sentences or verb-object structures, clearly stating the operation object, operation, and expected result.
- Keep the same name for the same concept to avoid ambiguity caused by arbitrary synonym mixing; explain or link professional terms on first occurrence.
- User-facing documents describe from the user's perspective, and developer-facing design documents describe from the developer's perspective; do not mix different reader perspectives in the same document.
- Report only readability or redundancy issues with clear evidence; do not treat personal writing preferences as defects.

**Judgment points**: Readability, redundancy, and wording suggestions → Low; when ambiguity or errors cause user operation failures, escalate to High/Medium per the specific rule.

### 2.14 Consistency of document outline and writing style

**Rule requirements**:

- Headings match the body content; headings are not overly broad or off-topic; sibling headings have consistent granularity.
- Document section order follows cognitive logic (overview/background → prerequisites → operation steps → examples → constraints/notes → references/FAQ); sibling sections should not be excessively imbalanced in length (such as a disparity of more than a hundredfold with no reasonable cause); split or adjust if necessary.
- Documents of the same type added or modified in the same batch should be consistent in section structure, heading style, terminology, table format, code example writing, and calling style; follow the majority style in the same batch or the repository's existing templates.
- New documents should refer to existing documents of the same type (such as API documentation templates, README templates, and design document templates) and must not introduce new structures that conflict with the repository's overall style; necessary structural adjustments should be explained in the PR description.
- Design documents (such as `docs/zh/design/**`) may organize sections according to implementation and design needs, but must still have accurate headings, clear hierarchy, and complete content.
- Do not report style issues based on personal preference; style inconsistencies must be able to point to a reference document, template, or same-batch document as evidence.

**Judgment points**: Outline, structure, or style inconsistencies → Low; when missing key sections or structural errors make the document impossible to understand or use, grade High/Medium per 2.1 or 4.3.

## 3. Compliance and Security Specifications

### 3.1 Sensitive words and internal classification markings

**Rule requirements**:

- External/public documents must not contain internal classification, audience scope, or internal management markings, such as "internal material", "internal document", "internal use only", "for internal use only", "internal public", "confidential", "secret", and "internal use" (case-insensitive).
- Do not include undisclosed internal version plans, project code names, organizational structures, internal contacts, ticket numbers, internal system addresses, or process information visible only internally.
- Do not use uncivil, discriminatory, or controversial wording; use the community sensitive word list and standard wording: for example, choose "single-click" or "click" according to the object, replace "crash" with "system crash/outage" according to context, and replace "land" with "log in".
- Exempt scenarios:
  - Field names, configuration items, enumeration values, etc. in code examples (such as `confidential: true`) are technical demonstration content and are not reported as sensitive words.
  - Negation or explanatory contexts (such as "this document does not contain confidential information" or "do not use the internal use only marking") are not reported.
  - Ordinary technical terms (such as "internal network", "internal thread", and "internal API") are judged in context and not matched mechanically.
  - When it is uncertain whether information is sensitive, handle conservatively, mark "To be confirmed", and let a human confirm.
- Leakage of real sensitive information (keys, passwords, undisclosed business information, etc.) is handled per 3.2; when citing external content, sensitive information must likewise not be introduced.

**Judgment points**: Leakage of real internal undisclosed information or security-sensitive information → High (Fatal when necessary); internal classification markings, non-standard wording, and advisory sensitive words → Medium/Low; code fields, negation contexts, and ordinary technical terms are not reported.

### 3.2 Privacy information protection

**Rule requirements**:

- Documents, examples, commands, log snippets, screenshots, tables, links, and image descriptions must not contain real personal privacy information, including: employee IDs, personal names (non-public citations), personal email addresses, phone numbers, home addresses, ID numbers, account credentials, keys, tokens, passwords, private keys, and other information that can locate an individual.
- Do not include real user, customer, or business data; test data should use obviously fictitious placeholders or reserved examples (such as `user@example.com`, `example.com`, and `192.0.2.1`).
- **HIXL adjustment**: Loopback/reserved/private addresses in technical examples (`127.0.0.1`, `0.0.0.0`, `::1`, `192.168.0.0/16`, `10.0.0.0/8`, and `172.16.0.0/12`), example ports, device IDs, process IDs, fd, example paths, and placeholders (such as `<host_ip>` and `/path/to/model`) are not reported as privacy information; real public/external addresses and host names/usernames/paths that can be associated with an individual must be reported.
- URLs, link text, image alt descriptions, and table content are also checked; screenshots must not expose real employee IDs, names, intranet addresses, keys, or unredacted data.
- Review reports and comments must not reproduce privacy or sensitive values verbatim; when explanation is necessary, use `[REDACTED]` or masking (such as `138****1234`) and describe only the location and type.
- When privacy or sensitive information is found, it is recommended to delete it or replace it with a placeholder and block merging after confirmation; suspected numeric strings (dates, ports, test IDs, etc.) must be judged in context to avoid false positives.
- When it is uncertain whether information is real private information, mark "To be confirmed" and let a human confirm; do not arbitrarily identify it and publicly disseminate it.

**Judgment points**: Real employee IDs, names, phone numbers, email addresses, keys, passwords, credentials, non-example IPs, etc. → High; involvement of undisclosed credentials, large amounts of personal information, or potential security/compliance incidents → Fatal; redacted data or data confirmed as fictitious examples are not reported.

### 3.3 Citation and copyright specifications

**Rule requirements**:

- When citing document-type materials such as product manuals, books, standards, and guides, use title marks `《》` with hyperlinks, such as `《[CANN Software Installation Guide](URL)》` and `《[Document Writing Specifications](URL)》`; do not write only the bare document name without providing a link.
- Code identifiers, variable names, function names, file names, and commands use inline code, not title marks.
- **HIXL adjustment**: Cross-references between internal repository documents use Markdown relative links (such as [Logging Specification](log_specification.md)) and may omit title marks; external formal document citations use `《》` + hyperlinks per the previous item. This adjustment is not fully consistent with the community citation rules; HIXL internal links prioritize availability and maintainability.
- When citing external articles, images, code, or charts, indicate the source and license and comply with the original work's license agreement; do not copy large amounts of copyrighted content, and reasonable citations should indicate the source and provide a link.
- Cited content should be accurate, necessary, and relevant to the context; do not distort the original meaning; citation links should point to stable, publicly accessible official addresses, not temporary or private addresses.
- When cited content is found inconsistent with the current repository version, note the applicable version or update the citation; do not cite undisclosed materials.

**Judgment points**: Citation format and annotation method suggestions → Low; citation errors or missing source attribution causing factual errors or copyright risks → Medium; confirmed infringement or citation of undisclosed materials → High (Fatal when necessary).

### 3.4 Correctness and readability of code examples

**Rule requirements**:

- Function names, class names, macros, configuration items, environment variables, parameter names, paths, and commands in code examples in documentation (including inline commands, code blocks, configuration snippets, directory trees, and commands/paths in tables) must actually exist in repository source code, headers, or scripts (public interfaces); do not fabricate APIs, parameters, or configuration items; verify by read-only source code search.
- Examples must be syntactically correct and compilable or runnable; if they are fragments, clearly mark the omitted parts, prerequisites, and dependencies; command examples should include necessary prerequisite steps, paths, parameters, and expected results.
- The calling method, parameter order, return value and error code handling, resource acquisition and release, thread/asynchronous wait semantics, and timing requirements of examples must be consistent with the source code; the language tag must match the actual language; variable and function naming, indentation, and style must comply with the target language and repository specifications.
- Configuration item default values, value ranges, units, environment variable names, and error codes in examples must be consistent with source code/configuration; do not use deprecated interfaces without migration instructions.
- Avoid unused variables, dead code, misleading comments, and redundant code unrelated to the example; comments should explain key logic rather than repeat the code; examples exceeding 40 lines should have section descriptions.
- Examples should have purpose descriptions and expected output/results before and after; for examples that depend on hardware, drivers, or a specific environment, note the prerequisites and "verify in the target environment".
- Real keys, personal paths, intranet addresses, privacy, or sensitive information must not be included (3.1, 3.2); example values should use placeholders or valid test values.
- The writing of the same API, parameter, and command should be consistent within the same batch of documents; example style should be consistent with examples of the same type in the repository.
- When unable to verify or validate locally, mark "To be confirmed/not verified" and do not falsely claim verification; evidence should give the source location (path:line number) or run results.

**Judgment points**: Non-existent symbols, syntax errors, wrong call/parameter/return value semantics, non-executable commands, wrong API prototypes → High; incomplete examples, missing prerequisites or output descriptions, default values inconsistent with source code but inferable → Medium; naming, comments, style, or examples over 40 lines without descriptions → Low.

## 4. HIXL-Specific Specifications

### 4.1 Chinese-English document synchronization and navigation

**Synchronization scope**:

- Markdown documents at corresponding paths under `docs/zh/` and `docs/en/` must exist in pairs and be semantically consistent; root `README.md` and `README_en.md` are synchronized in pairs.
- **HIXL adjustment**: `docs/{zh,en}/api/**` and `docs/{zh,en}/guide/**` are maintained by the documentation translation/generation flow and are not required to be manually synchronized in this specification (following the repository's existing convention); other paths (`design/`, `contributions/`, `manual/`, `quick_start.md`, `build.md`, `FabricMem.md`, READMEs, etc.) must be synchronously updated with Chinese and English technical content.
- When documents are added, deleted, moved, or renamed, synchronously maintain the entries, order, titles, and paths in `docs/zh/.nav.yaml` and `docs/en/.nav.yaml` (or the navigation configuration currently used by the repository); synchronously update directory READMEs, index pages, and language cross-links; no orphan pages without navigation entries may be produced.

**Synchronized content**:

- Technical and structural content that must be consistent: API names/signatures/parameters/return values/error codes, feature descriptions, default values/value ranges, configuration items/environment variables, commands/paths/steps/prerequisites, example code, table data, product support scope and product tags, links and anchors, table/figure numbering and content, terminology, and proper nouns.
- English documents should be written in English, without retaining whole untranslated Chinese paragraphs; English headings, terminology case, spelling, and punctuation spacing follow English conventions; Chinese and English navigation titles correspond.
- If a Chinese change only involves Chinese wording, typos, or typography without changing technical meaning, the English version need not be synchronized; if it changes technical semantics, facts, parameters, flows, links, or navigation, the corresponding English content must be updated synchronously. If it truly cannot be completed in the same PR, the PR description must clearly state the unsynchronized items and follow-up plan, and there must be no broken links or contradictions.
- If a new document has no English version yet, prefer to complete it in the same PR; if it cannot be completed, explain in the PR description and ensure navigation/links do not become invalid, and supplement it later as required by the project.

**Navigation and index checks**:

- Links in navigation files and index pages must have existing targets, titles must be consistent with the target documents, and entries must be correctly categorized; no duplicate navigation entries or pages without entry points.
- Although `docs/zh/api/**` and `docs/en/api/**` are not subject to mandatory manual synchronization, when new interfaces/classes are added to index pages, navigation entries and links should still remain valid; see 4.3 for public API documentation synchronization requirements.

**Judgment points**: Contradictions in Chinese-English technical content, missing key sections, broken navigation links, or orphan pages → High; untranslated non-key sections, inconsistent navigation order/titles, minor English issues → Medium/Low; pure translation wording differences are not reported.

### 4.2 External documentation wording and positioning

**Applicable scope**: User- or developer-facing documents such as `docs/zh/manual/**`, `docs/en/manual/**`, `docs/zh/guide/**`, `docs/en/guide/**`, `docs/zh/quick_start.md`, `docs/en/quick_start.md`, `docs/zh/api/**`, `docs/en/api/**`, `docs/zh/FabricMem.md`, `docs/en/FabricMem.md`, root `README.md` and `README_en.md`, `examples/**/README.md`, and `benchmarks/**/README.md`.

**Rule requirements**:

- External documentation should describe features, usage scenarios, operation steps, parameters/constraints, expected results, and error handling from the user's perspective, in objective, accurate, and reproducible language.
- External documentation must not describe internal implementation flows, internal classes/functions/file names/macros/private data structures, internal call stacks, internal state machines, internal thread models or algorithm implementation details, internal joint debugging/review/development processes, internal milestones/plans, internal code names, or internal environment IPs/machine names/employee IDs.
- Internal implementation mechanisms should be translated into externally effective conditions, observable behavior, or usage constraints; for example, write "When environment variable X is not set, default value Y is used" instead of describing internal `if` branches; write "This interface returns error code E under condition Z" instead of internal thread pool or queue implementations.
- Descriptions of parameters, configuration items, environment variables, and error codes describe only their function, value range, default value, unit, constraints, and impact on users, not internal implementation variables or internal call relationships; names of public APIs, configuration items, environment variables, error codes, and command-line options may be used.
- External documentation must not use internal tones such as "we", "internal implementation", or "developers"; must not exaggerate performance or features; and must not describe undisclosed or unverified capabilities; performance data should state the environment, version, unit, and test conditions.
- Design documents (`docs/zh/design/**` and `docs/en/design/**`) are developer-facing and may include necessary internal design descriptions and implementation details, but must comply with 3.1 and 3.2 (no internal sensitive information or privacy), and descriptions must be consistent with the implementation (2.12).
- Internal symbols (internal functions, private macros, internal file paths) appearing in external descriptions such as examples/READMEs should be reported; public APIs, configuration items, environment variables, error codes, etc. are excluded.

**Judgment points**: Leakage of internal sensitive information or misleading users into incorrect use → High; internal implementation details/internal symbols appearing without leaking sensitive information → Medium; wording perspective or tone suggestions → Low.

### 4.3 External API documentation and header file comments

**Applicable scope**:

- Public classes, structs, enums, macros, and function declarations added or modified in public headers (`.h`) under directories such as `include/hixl/`, `include/adxl/`, `include/cs/`, and `include/llm_datadist/`.
- `docs/zh/api/cpp/`, `docs/zh/api/python/` and corresponding data structure, error code, and index documents; publicly exported Python interfaces in `src/python/`.
- `docs/en/api/**` is maintained by the translation flow and is not in the mandatory manual synchronization scope of this specification; however, existing links and index validity must not be broken.

**Synchronization and coverage requirements**:

- After modifying public headers or Python bindings, synchronously update the corresponding `docs/zh/api/` documentation (API description, data structures, error codes, index README); newly added public interfaces/classes must be listed in the index; deprecated interfaces must be marked `deprecated`, with alternatives described and kept searchable in the index; internal interfaces must not be written into public API documentation.
- External API documentation sections are tailored by interface type, but key sections must not be missing: feature description, function prototype/signature, parameter description (name, type, direction, meaning, unit, value range, default value), return value/error code description, constraints and notes, usage example, product support (when product differences are involved), and related interfaces. Corresponding Python API sections: feature description, parameters, return values/exceptions, constraints, and examples.
- Function names, class names, namespaces, parameter types/names/order/count, return types, `const`/default values, macro definitions, and exception descriptions in documentation must be strictly consistent with headers, implementation, or Python bindings; overloads and default parameters must not be omitted; default values, value ranges, units, error codes, return value semantics, and constraints must be consistent with source code.
- Examples must use public interfaces and be compilable or importable (verified when the environment allows; when unable to verify, mark "not verified in the target environment"); initialization, call order, resource release, asynchronous waiting, and error handling in examples must be consistent with source code.
- Header comment (Doxygen) requirements: check public API function declarations added or modified in this diff according to HC-1 to HC-9 in [header-comment-spec.md](../../../../.agents/skills/hixl-review/references/header-comment-spec.md):
  - HC-1 Provide a Doxygen block comment → Medium.
  - HC-2 `@brief` exists, concise and accurate, consistent with the function name/function → Low.
  - HC-3 Mark the direction `[in]`/`[out]`/`[in,out]` for each parameter → Medium.
  - HC-4 Mark units and value ranges for parameters such as values, time, size, capacity, and handles → Medium.
  - HC-5 `@return` describes success/failure return values or error code semantics → Low.
  - HC-6 Provide inline comments for public struct/enum members → Low.
  - HC-7 Comment style and unit marking are consistent within the same header file → Low.
  - HC-8 `@param` parameter names strictly match the function prototype → Medium.
  - HC-9 Comments do not repeat descriptions synonymous with the function name/parameter name → Low.
- Header comment language should be consistent with the existing style of the header file; keep consistent within the same header file, without forcing a Chinese-English switch. Parameter names, types, directions, units, and return values in header comments must be consistent with the implementation and follow [cpp-general.md](cpp-general.md) and other related specifications.
- Public API documentation and header comments must not leak internal implementation details (4.2), but must fully describe public behavior, contracts, constraints, and error codes.

**Judgment points**: Prototypes/parameters/return values/error codes/default values inconsistent with source code, missing key sections, unusable examples, public interfaces missing from the index or dangling links, inconsistent Python signatures → High; incomplete sections that do not affect calling, missing units/ranges in parameter descriptions, HC-1/3/4/8 → Medium; HC-2/5/6/7/9 and style issues → Low.

### 4.4 Product models and product tags

**Rule requirements**:

- Product models use official full names, written consistently with official materials, such as `Ascend 950PR`, `Ascend 950DT`, `Ascend 950PR&950DT`, `Ascend 960DT`, and `Ascend 910B`; do not use internal/informal abbreviations such as `Ascend950`, `950PR series`, `950PR & 950DT` (spaces inside official names are retained per official usage), `Ascend 950` (unless it is the official collective name), or `A5`.
- API/CLI parameter values, configuration item values, and model strings in code examples are retained as required by source code or tools and are not rewritten by natural-language naming rules; strings appearing in value-passing/example contexts are not reported as product model variants.
- Documentation for interfaces, functions, or features involving multi-product differences should include a "Product Support" section or table clarifying supported, unsupported, and conditionally supported items and conditions; when support changes, synchronously update the documentation and product tags (4.3, 4.6).
- When using product tags (such as `<!-- npu="960" id4 -->...<!-- end id4 -->`), the following must be satisfied:
  - Tag values are valid and belong to the set of product tag values already adopted by the repository.
  - `id` is unique within the same document; start and end tags are paired, not nested, and do not repeatedly cover the same content.
  - The model described in the text within the tag block is consistent with the tag value; the product support conclusion of the section/table containing the tag block is consistent with the tag.
  - Product tags are placed in the "Product Support" section or in a support paragraph/list item below the corresponding table; they must not be inserted inside a table row or break the table structure.
  - Tag writing, case, and spacing are consistent with the repository's existing product tag specifications.
- When product tags are not used, the product support table/description must also be accurate and complete; do not rely solely on tags while lacking visible product support descriptions.
- If HIXL is included in community product documentation (comterms) management, product documentation naming, coverage, indexing, and tag maintenance follow the community product documentation specifications; before inclusion, product tags already in use must still satisfy the format, pairing, and consistency requirements of this rule.
- When the product support scope cannot be confirmed, mark "To be confirmed" and do not speculate; existing non-standard model variants are not batch-modified (1.4), and new or modified places follow this rule.

**Judgment points**: Invalid tag values, unpaired start/end tags, duplicate `id`, or contradictions between tags and visible models/product support conclusions → High; missing product support sections, non-standard model writing that does not affect understanding, or missed tag coverage → Medium; product name style or conditionally allowed abbreviations → Low.

### 4.5 Consistency of README, examples, and script descriptions with code

**Rule requirements**:

- Root `README.md`/`README_en.md` and READMEs in each directory must be consistent with the actual repository: project introduction, directory structure, environment prerequisites (CANN build version ≥9.2.0 and runtime version ≥8.5, subject to the repository's current declaration), build and test commands, example commands, parameter descriptions, expected results, documentation entry points, contribution guide, license, and support information.
- Build, test, and example commands use the repository's standard entry points (such as `bash build.sh`, `bash build.sh --examples`, and `bash tests/run_test.sh`), with parameters consistent with the script implementation; expired commands, paths, branches, parameters, or invalid links must not appear.
- Directory trees, file lists, and example/benchmark lists must be consistent with the actual repository directories; when examples or benchmarks are added, deleted, or moved, synchronously update indexes such as `examples/README.md`, `examples/README_en.md`, `benchmarks/README.md`, and `benchmarks/README_en.md`.
- Each runnable example or benchmark directory under `examples/` and `benchmarks/` should have a README (in Chinese-English pairs, 4.1), containing: purpose, dependencies and environment prerequisites, build method, run commands, parameter descriptions, expected output/results, and FAQs; the build method, environment variables, and configuration used by example code must be consistent with the top-level build script.
- Scripts, files, configuration items, environment variables, default values, ports, permissions, and device requirements referenced in READMEs must exist in the repository and be consistent with the source code; checks that cannot be executed automatically or require specific hardware/environments should note "verify in the target environment", and must not claim to have been verified.
- Usage, parameters, environment variables, and exit code descriptions of scripts themselves must be consistent with the script implementation; when script behavior is added or modified, synchronously update the description documentation; deprecated entry points or parameters should have migration instructions.
- CANN version requirements, configuration default values, error codes, environment variables, and product support referenced in documentation must be consistent with source code, configuration files, and scripts; when source code changes, synchronously update them per 4.6.

**Judgment points**: Wrong key commands, prerequisites, paths, configuration items, environment variables, or default values that make the product unusable or mislead users → High; incomplete directory trees/lists, missing sections, or incomplete example descriptions → Medium; wording and organization suggestions → Low. Commands that cannot be verified due to environment limitations must be marked as unverified in the review report/PR description.

### 4.6 Document change linkage synchronization

**Rule requirements**:

- Code changes trigger documentation synchronization:
  - Modifying public APIs, headers, or Python bindings → synchronize `docs/zh/api/` documentation and header comments (4.3).
  - Modifying behavior, default values, configuration items, environment variables, error codes, or constraints → synchronize user manuals, guides, API documentation, READMEs, and example descriptions.
  - Modifying build/test scripts or entry points → synchronize commands and descriptions in READMEs, `precommit_guide.md`, and the contribution guide.
  - Modifying product support scope → synchronize product support sections, tables, and product tags (4.4).
  - Modifying directories, files, or scripts → synchronize directory trees, lists, links, and navigation; deleting, renaming, or moving documents → synchronize all references, navigation, indexes, Chinese-English correspondence, and link text.
- Documentation changes trigger linkage:
  - Adding, deleting, renaming, or moving documents → synchronize `docs/zh/.nav.yaml`, `docs/en/.nav.yaml`, directory indexes/READMEs, Chinese-English correspondence, and language cross-links (4.1).
  - Modifying headings or anchors → synchronize links referencing that heading/anchor; modifying images/resources → synchronize paths and alt text.
  - Modifying terminology or product names → check full-document consistency (2.10, 2.12); modifying tables/parameters → check consistency of related tables and lists (2.3).
- PR and review requirements:
  - PR descriptions and review reports must state the check results for the logging specification and the documentation specification; check items not executed or not verified (such as environment-dependent examples, external link access, and examples that cannot be built) must list the reason and impact scope.
  - If code changes should synchronize documentation according to this specification but do not, it should be reported as an issue (graded per 4.1/4.3/4.5) and must not be ignored by default; for changes that only modify code and do not involve public behavior/interfaces/configuration/commands, the basis for not requiring documentation synchronization should be stated in the review conclusion.
  - Documentation changes should also check whether the logging specification is affected (for example, log examples and log behavior descriptions in the documentation); code changes should check both log output under the logging specification and documentation content under the documentation specification, without omitting either.

**Judgment points**: Key documentation not synchronized after API, configuration, command, or behavior changes, causing user errors or contradictions between documentation and implementation → High; Chinese-English, navigation, index, or cross-reference not synchronized but main content updated → Medium; optional synchronization items or follow-up optimization → Low; unverified items not stated are handled per the corresponding rule.

## 5. Relationship with the Logging Specification and Code Review

### 5.1 Logging and documentation specifications checked in parallel

- The logging specification is in [Logging Specification](log_specification.md), applicable to log printing, log levels, log content, error reporting, CHECK macros, and log security in C/C++/Python and other code; this specification applies to Markdown documents, user-visible comments, documentation descriptions, READMEs, and example descriptions.
- In HIXL code development and code review, both specifications are mandatory checks: new or modified code must scan both log output (per the logging specification) and related documentation, comments, and examples (per this specification); neither may be omitted.
- Report the same issue only once under the most specific specification: pure log content/level/format issues follow the logging specification; pure documentation structure, typography, and synchronization issues follow this specification; when log examples or log behavior described in documentation involve both, classify by the nature of the issue first and note the related rule in the report without duplicate counting.
- Ordinary comments in code (non-public-header Doxygen comments, non-user documentation) are primarily governed by the coding specification and the logging specification; this specification checks only applicable items such as Chinese typos, sensitive/private information, and code example semantics.

### 5.2 Relationship with existing specifications and historical numbering

- This specification replaces the documentation writing part of the original `docs_specification.md`; original Chapter 1 log rules 1.1–1.11 have been migrated and refined into the [Logging Specification](log_specification.md), and new code and reviews follow the logging specification.
- The original rule 2.1 "Document tables and list items must be complete item by item" is migrated to 2.3 of this specification, retaining the original number mapping note; historical review reports referencing old rule 2.1 should be understood as 2.3.
- This specification applies in parallel with [cpp-general.md](cpp-general.md), [cpp-style.md](cpp-style.md), [cpp-abi.md](cpp-abi.md), [cpp-param-validation.md](cpp-param-validation.md), [cpp-secure.md](cpp-secure.md), and [python-secure.md](python-secure.md); code specification examples involved in documentation must also comply with the corresponding coding specifications.
- When the community specification and this specification conflict, handle per 1.2; content not covered by this specification follows the community specification.

## 6. References

- [Logging Specification](log_specification.md)
- [C++ General Coding Specifications](cpp-general.md)
- [C++ Style Specifications](cpp-style.md)
- [C++ ABI Specifications](cpp-abi.md)
- [C++ Parameter Validation Specifications](cpp-param-validation.md)
- [C++ Secure Coding Specifications](cpp-secure.md)
- [Python Secure Coding Specifications](python-secure.md)
- [HIXL Code Review Skill](../../../../.agents/skills/hixl-review/SKILL.md)
- [Header Comment Check Specification](../../../../.agents/skills/hixl-review/references/header-comment-spec.md)
- [CANN Community Document Writing Specifications](https://gitcode.com/cann/community/blob/master/contributor/docs/document_writing_specs.md)
- [cannbot-skills docs-common-review](https://gitcode.com/cann/cannbot-skills/tree/master/infra/docs-common-review)
- [Ascend Glossary](https://www.hiascend.com/document/detail/zh/Glossary/gls/gls_0001.html)
