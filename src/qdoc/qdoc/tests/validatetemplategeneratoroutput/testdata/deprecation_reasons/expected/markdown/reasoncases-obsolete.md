# Obsolete Members for ReasonCases

**The following members of ReasonCases are deprecated.** They're provided to keep old source code working, but we strongly advise against using them in new code.

[ReasonCases](reasoncases.md)reference page


## Public Functions

| Member | Description |
| --- | --- |
| `void bare()` |  |
| `void blockBoundary()` |  |
| `void markupFirst()` |  |
| `void metadataBoundary()` |  |
| `void nextLineVersion()` |  |
| `void obsolete()` |  |
| `void old()` |  |
| `void punctuation()` |  |
| `void sharedOne()` |  |
| `void sharedTwo()` |  |
| `void versionOnly()` |  |

## Member Function Documentation

<a id="bare"></a>
### void bare()

This function is deprecated. We strongly advise against using it in new code.

The bare command does not capture this body paragraph.
<a id="blockBoundary"></a>
### void blockBoundary()

This function is deprecated since 6.2. We strongly advise against using it in new code. A reason ending at an admonition.

> **Note:** This note belongs to the body.

<a id="markupFirst"></a>
### void markupFirst()

This function is deprecated since 6.2. We strongly advise against using it in new code. [replacement()](reasoncases.md#replacement) is the replacement.

<a id="metadataBoundary"></a>
### void metadataBoundary()

This function is deprecated since 6.2. We strongly advise against using it in new code. A reason ending at a metadata command.

This body paragraph follows the metadata command.
This function was introduced in Qt 6.0.

<a id="nextLineVersion"></a>
### void nextLineVersion()

This function is deprecated. We strongly advise against using it in new code.

[6.2] starts the body, not an optional version or reason.
<a id="obsolete"></a>
### void obsolete()

This function is deprecated. We strongly advise against using it in new code. Use [replacement()](reasoncases.md#replacement) instead.

The obsolete operation description.
<a id="old"></a>
### void old()

This function is deprecated since 6.2. We strongly advise against using it in new code. Use [replacement()](reasoncases.md#replacement) instead. This reason wraps and contains **emphasis** and `code`. **Use [replacement()](reasoncases.md#replacement) with `safeMode`**.

A body paragraph before the command.
A body paragraph after the reason.
<a id="punctuation"></a>
### void punctuation()

This function is deprecated since 6.2. We strongly advise against using it in new code. . The period immediately after the version is preserved.

<a id="sharedOne"></a>
### void sharedOne()

<a id="sharedTwo"></a>
### void sharedTwo()

These functions are deprecated since 6.2. We strongly advise against using them in new code. Both operations are replaced by [replacement()](reasoncases.md#replacement).

This shared body is rendered once.
<a id="versionOnly"></a>
### void versionOnly()

This function is deprecated since 6.2. We strongly advise against using it in new code.

The version-only command does not capture this body paragraph.

---

*Built with QDoc's template engine.*
