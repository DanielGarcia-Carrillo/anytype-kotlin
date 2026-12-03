package com.anytypeio.anytype.presentation.editor.editor

import com.anytypeio.anytype.core_models.Block
import com.anytypeio.anytype.core_models.Id
import com.anytypeio.anytype.domain.editor.Editor.Cursor
import com.anytypeio.anytype.domain.editor.Editor.Focus
import com.anytypeio.anytype.presentation.editor.Editor
import com.anytypeio.anytype.presentation.editor.editor.pattern.Matcher
import com.anytypeio.anytype.presentation.editor.editor.pattern.Pattern
import com.anytypeio.anytype.presentation.editor.model.TextUpdate

interface Interactor {

    class TextInteractor(
        private val proxies: Editor.Proxer,
        private val stores: Editor.Storage,
        private val matcher: Matcher<Pattern>
    ) {

        /**
         * Saves [update], or converts its block when the text holds a markdown shortcut.
         * @return true when a markdown shortcut converted the block: the text of
         * [update] then never reaches the saves pipeline.
         */
        suspend fun consume(update: TextUpdate, context: Id): Boolean {
            if (update is TextUpdate.Default) {
                proxies.saves.send(update)
                return false
            } else if (update is TextUpdate.Pattern) {
                val patterns = matcher.match(update.text)
                when {
                    patterns.isEmpty() -> {
                        if (convertExistingText(update, context)) return true
                        proxies.saves.send(update)
                        return false
                    }
                    patterns.contains(Pattern.NUMBERED) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.Text(
                            style = Block.Content.Text.Style.NUMBERED
                        )
                    )
                    patterns.contains(Pattern.CHECKBOX) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.Text(
                            style = Block.Content.Text.Style.CHECKBOX
                        )
                    )
                    patterns.contains(Pattern.BULLET) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.Text(
                            style = Block.Content.Text.Style.BULLET
                        )
                    )
                    patterns.contains(Pattern.H1) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.Text(
                            style = Block.Content.Text.Style.H1
                        )
                    )
                    patterns.contains(Pattern.H2) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.Text(
                            style = Block.Content.Text.Style.H2
                        )
                    )
                    patterns.contains(Pattern.H3) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.Text(
                            style = Block.Content.Text.Style.H3
                        )
                    )
                    patterns.contains(Pattern.QUOTE) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.Text(
                            style = Block.Content.Text.Style.QUOTE
                        )
                    )
                    patterns.contains(Pattern.TOGGLE) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.Text(
                            style = Block.Content.Text.Style.TOGGLE
                        )
                    )
                    patterns.contains(Pattern.DIVIDER_LINE) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.DividerLine
                    )
                    patterns.contains(Pattern.DIVIDER_DOTS) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.DividerDots
                    )
                    patterns.contains(Pattern.SNIPPET) -> replaceBy(
                        context = context,
                        target = update.target,
                        prototype = Block.Prototype.Text(
                            style = Block.Content.Text.Style.CODE_SNIPPET
                        )
                    )
                    else -> {
                        proxies.saves.send(update)
                        return false
                    }
                }
                return true
            }
            return false
        }

        /**
         * A markdown shortcut typed at the start of a block that already has text,
         * such as "## " in front of "Title": the shortcut is the whole text before
         * the cursor. The block keeps its id, children and the text after the
         * shortcut with its marks, and takes the style of the shortcut.
         * @return true when the block was converted
         */
        private suspend fun convertExistingText(
            update: TextUpdate.Pattern,
            context: Id
        ): Boolean {
            val cursor = update.cursor ?: return false
            if (cursor <= 0 || cursor >= update.text.length) return false
            val style = matcher
                .match(update.text.substring(0, cursor))
                .firstNotNullOfOrNull { it.textStyle() }
                ?: return false

            val document = stores.document.get()
            val target = document.find { it.id == update.target } ?: return false
            val content = target.content as? Block.Content.Text ?: return false
            if (!canTurnInto(document, target, content, style)) return false

            val text = update.text.substring(cursor)
            // Code has no marks: desktop drops them on this conversion too.
            val marks = if (style == Block.Content.Text.Style.CODE_SNIPPET) {
                emptyList()
            } else {
                update.markup.shiftedBy(-cursor)
            }

            // The turn-into payload renders from the local document, so it must
            // already carry the text without the shortcut.
            stores.document.update(
                document.map { block ->
                    if (block.id == target.id)
                        block.copy(content = content.copy(text = text, marks = marks))
                    else
                        block
                }
            )
            proxies.intents.send(
                Intent.Text.UpdateText(
                    context = context,
                    target = target.id,
                    text = text,
                    marks = marks
                )
            )
            // The cursor stood right after the shortcut, which is now the start.
            stores.focus.update(
                Focus(
                    target = Focus.Target.Block(target.id),
                    cursor = Cursor.Start
                )
            )
            proxies.intents.send(
                Intent.Text.TurnInto(
                    context = context,
                    targets = listOf(target.id),
                    style = style
                )
            )
            return true
        }

        private fun canTurnInto(
            document: List<Block>,
            target: Block,
            content: Block.Content.Text,
            style: Block.Content.Text.Style
        ): Boolean {
            // Typing "- " in front of a bullet keeps the characters as text.
            if (content.style == style) return false
            when (content.style) {
                Block.Content.Text.Style.TITLE,
                Block.Content.Text.Style.DESCRIPTION,
                Block.Content.Text.Style.CODE_SNIPPET -> return false
                else -> Unit
            }
            // A heading such as "1. Introduction" keeps its number.
            if (content.isHeader() && style == Block.Content.Text.Style.NUMBERED) return false
            // A table cell can only hold a paragraph.
            val parent = document.find { it.children.contains(target.id) }
            if (parent?.content is Block.Content.TableRow) return false
            return true
        }

        private fun Block.Content.Text.isHeader(): Boolean = when (style) {
            Block.Content.Text.Style.H1,
            Block.Content.Text.Style.H2,
            Block.Content.Text.Style.H3,
            Block.Content.Text.Style.H4 -> true
            else -> false
        }

        /**
         * Text style of a shortcut that can keep the text of the block, or null
         * for a shortcut that creates a block without text, such as a divider.
         */
        private fun Pattern.textStyle(): Block.Content.Text.Style? = when (this) {
            Pattern.NUMBERED -> Block.Content.Text.Style.NUMBERED
            Pattern.CHECKBOX -> Block.Content.Text.Style.CHECKBOX
            Pattern.BULLET -> Block.Content.Text.Style.BULLET
            Pattern.H1 -> Block.Content.Text.Style.H1
            Pattern.H2 -> Block.Content.Text.Style.H2
            Pattern.H3 -> Block.Content.Text.Style.H3
            Pattern.QUOTE -> Block.Content.Text.Style.QUOTE
            Pattern.TOGGLE -> Block.Content.Text.Style.TOGGLE
            Pattern.SNIPPET -> Block.Content.Text.Style.CODE_SNIPPET
            Pattern.DIVIDER_LINE,
            Pattern.DIVIDER_DOTS -> null
        }

        private fun List<Block.Content.Text.Mark>.shiftedBy(
            offset: Int
        ): List<Block.Content.Text.Mark> = mapNotNull { mark ->
            val start = (mark.range.first + offset).coerceAtLeast(0)
            val end = mark.range.last + offset
            if (end <= start) null else mark.copy(range = start..end)
        }

        private suspend fun replaceBy(
            context: Id,
            target: Id,
            prototype: Block.Prototype
        ) {
            proxies.intents.send(
                Intent.CRUD.Replace(
                    context = context,
                    target = target,
                    prototype = prototype
                )
            )
        }
    }
}