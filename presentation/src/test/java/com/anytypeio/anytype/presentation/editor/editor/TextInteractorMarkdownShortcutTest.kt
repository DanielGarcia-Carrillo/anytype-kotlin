package com.anytypeio.anytype.presentation.editor.editor

import com.anytypeio.anytype.core_models.Block
import com.anytypeio.anytype.core_models.Id
import com.anytypeio.anytype.core_models.ext.content
import com.anytypeio.anytype.domain.editor.Editor.Cursor
import com.anytypeio.anytype.domain.editor.Editor.Focus
import com.anytypeio.anytype.presentation.editor.Editor
import com.anytypeio.anytype.presentation.editor.editor.pattern.DefaultPatternMatcher
import com.anytypeio.anytype.presentation.editor.model.TextUpdate
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * A markdown shortcut typed at the start of a block that already has text
 * converts the block and keeps the text.
 */
@OptIn(ExperimentalCoroutinesApi::class)
class TextInteractorMarkdownShortcutTest {

    private val context: Id = "root"
    private val proxies = Editor.Proxer()
    private val stores = Editor.Storage()
    private val interactor = Interactor.TextInteractor(
        proxies = proxies,
        stores = stores,
        matcher = DefaultPatternMatcher()
    )

    private val intents = mutableListOf<Intent>()
    private val saves = mutableListOf<TextUpdate?>()

    private fun TestScope.collectProxies() {
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
            proxies.intents.stream().collect { intents.add(it) }
        }
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
            proxies.saves.stream().collect { saves.add(it) }
        }
    }

    private fun givenDocument(
        target: Block,
        parent: Block.Content = Block.Content.Smart
    ) {
        stores.document.update(
            listOf(
                Block(
                    id = context,
                    fields = Block.Fields.empty(),
                    content = parent,
                    children = listOf(target.id)
                ),
                target
            )
        )
    }

    private fun textBlock(
        text: String,
        style: Block.Content.Text.Style = Block.Content.Text.Style.P,
        marks: List<Block.Content.Text.Mark> = emptyList(),
        children: List<Id> = emptyList()
    ) = Block(
        id = "block",
        fields = Block.Fields.empty(),
        children = children,
        content = Block.Content.Text(text = text, marks = marks, style = style)
    )

    private fun bold(range: IntRange) = Block.Content.Text.Mark(
        range = range,
        type = Block.Content.Text.Mark.Type.BOLD
    )

    private fun turnInto(target: Block, style: Block.Content.Text.Style) =
        intents.filterIsInstance<Intent.Text.TurnInto>().single().let {
            assertEquals(context, it.context)
            assertEquals(listOf(target.id), it.targets)
            assertEquals(style, it.style)
        }

    private fun updatedText(target: Block): Intent.Text.UpdateText =
        intents.filterIsInstance<Intent.Text.UpdateText>().single().also {
            assertEquals(target.id, it.target)
        }

    @Test
    fun `should turn block with text into h2 and keep the text after the shortcut`() = runTest {
        collectProxies()
        val block = textBlock(text = "Hello", marks = listOf(bold(0..5)))
        givenDocument(block)

        // The span over "Hello" grows over the inserted prefix.
        val converted = interactor.consume(
            TextUpdate.Pattern(
                target = block.id,
                text = "## Hello",
                markup = listOf(bold(0..8)),
                cursor = 3
            ),
            context
        )

        assertTrue(converted)
        assertEquals(emptyList<TextUpdate?>(), saves)
        val update = updatedText(block)
        assertEquals("Hello", update.text)
        assertEquals(listOf(bold(0..5)), update.marks)
        turnInto(block, Block.Content.Text.Style.H2)
        assertTrue(intents.first() is Intent.Text.UpdateText)

        val local = stores.document.get().first { it.id == block.id }.content<Block.Content.Text>()
        assertEquals("Hello", local.text)
        assertEquals(listOf(bold(0..5)), local.marks)
        assertEquals(
            Focus(target = Focus.Target.Block(block.id), cursor = Cursor.Start),
            stores.focus.current()
        )
    }

    @Test
    fun `should convert every text shortcut in front of existing text`() = runTest {
        collectProxies()
        val cases = mapOf(
            "# " to Block.Content.Text.Style.H1,
            "## " to Block.Content.Text.Style.H2,
            "### " to Block.Content.Text.Style.H3,
            "* " to Block.Content.Text.Style.BULLET,
            "- " to Block.Content.Text.Style.BULLET,
            "+ " to Block.Content.Text.Style.BULLET,
            "1. " to Block.Content.Text.Style.NUMBERED,
            "[] " to Block.Content.Text.Style.CHECKBOX,
            "\" " to Block.Content.Text.Style.QUOTE,
            "> " to Block.Content.Text.Style.TOGGLE,
            "``` " to Block.Content.Text.Style.CODE_SNIPPET
        )
        cases.forEach { (shortcut, style) ->
            intents.clear()
            val block = textBlock(text = "text")
            givenDocument(block)

            val converted = interactor.consume(
                TextUpdate.Pattern(
                    target = block.id,
                    text = shortcut + "text",
                    markup = emptyList(),
                    cursor = shortcut.length
                ),
                context
            )

            assertTrue(shortcut, converted)
            assertEquals(shortcut, "text", updatedText(block).text)
            turnInto(block, style)
        }
    }

    @Test
    fun `should drop marks when the shortcut turns the block into code`() = runTest {
        collectProxies()
        val block = textBlock(text = "val x", marks = listOf(bold(0..3)))
        givenDocument(block)

        interactor.consume(
            TextUpdate.Pattern(
                target = block.id,
                text = "``` val x",
                markup = listOf(bold(4..7)),
                cursor = 4
            ),
            context
        )

        assertEquals(emptyList<Block.Content.Text.Mark>(), updatedText(block).marks)
        turnInto(block, Block.Content.Text.Style.CODE_SNIPPET)
    }

    @Test
    fun `should keep children when converting a toggle`() = runTest {
        collectProxies()
        val block = textBlock(
            text = "Section",
            style = Block.Content.Text.Style.TOGGLE,
            children = listOf("child")
        )
        givenDocument(block)

        interactor.consume(
            TextUpdate.Pattern(
                target = block.id,
                text = "- Section",
                markup = emptyList(),
                cursor = 2
            ),
            context
        )

        // Turn into keeps the block id, so its children stay with it.
        assertTrue(intents.none { it is Intent.CRUD.Replace })
        turnInto(block, Block.Content.Text.Style.BULLET)
    }

    @Test
    fun `should save text when the shortcut is not right before the cursor`() = runTest {
        collectProxies()
        val block = textBlock(text = "## Hello")
        givenDocument(block)

        // Typing at the end of a block whose text starts with "## ".
        val update = TextUpdate.Pattern(
            target = block.id,
            text = "## Hello!",
            markup = emptyList(),
            cursor = 9
        )
        val converted = interactor.consume(update, context)

        assertFalse(converted)
        assertEquals(listOf<TextUpdate?>(update), saves)
        assertEquals(emptyList<Intent>(), intents)
    }

    @Test
    fun `should save text when the cursor is unknown`() = runTest {
        collectProxies()
        val block = textBlock(text = "Hello")
        givenDocument(block)

        val update = TextUpdate.Pattern(
            target = block.id,
            text = "## Hello",
            markup = emptyList()
        )

        assertFalse(interactor.consume(update, context))
        assertEquals(listOf<TextUpdate?>(update), saves)
        assertEquals(emptyList<Intent>(), intents)
    }

    @Test
    fun `should keep the characters when the block already has the style`() = runTest {
        collectProxies()
        val block = textBlock(text = "item", style = Block.Content.Text.Style.BULLET)
        givenDocument(block)

        val update = TextUpdate.Pattern(
            target = block.id,
            text = "- item",
            markup = emptyList(),
            cursor = 2
        )

        assertFalse(interactor.consume(update, context))
        assertEquals(listOf<TextUpdate?>(update), saves)
    }

    @Test
    fun `should keep the number of a heading`() = runTest {
        collectProxies()
        val block = textBlock(text = "Introduction", style = Block.Content.Text.Style.H2)
        givenDocument(block)

        val update = TextUpdate.Pattern(
            target = block.id,
            text = "1. Introduction",
            markup = emptyList(),
            cursor = 3
        )

        assertFalse(interactor.consume(update, context))
        assertEquals(listOf<TextUpdate?>(update), saves)
    }

    @Test
    fun `should not turn a divider shortcut in front of text into a divider`() = runTest {
        collectProxies()
        val block = textBlock(text = "text")
        givenDocument(block)

        val update = TextUpdate.Pattern(
            target = block.id,
            text = "--- text",
            markup = emptyList(),
            cursor = 4
        )

        assertFalse(interactor.consume(update, context))
        assertEquals(listOf<TextUpdate?>(update), saves)
        assertEquals(emptyList<Intent>(), intents)
    }

    @Test
    fun `should not convert a table cell`() = runTest {
        collectProxies()
        val block = textBlock(text = "cell")
        givenDocument(block, parent = Block.Content.TableRow(isHeader = false))

        val update = TextUpdate.Pattern(
            target = block.id,
            text = "# cell",
            markup = emptyList(),
            cursor = 2
        )

        assertFalse(interactor.consume(update, context))
        assertEquals(listOf<TextUpdate?>(update), saves)
    }

    @Test
    fun `should keep replacing an empty block typed with only the shortcut`() = runTest {
        collectProxies()
        val block = textBlock(text = "")
        givenDocument(block)

        val converted = interactor.consume(
            TextUpdate.Pattern(
                target = block.id,
                text = "## ",
                markup = emptyList(),
                cursor = 3
            ),
            context
        )

        assertTrue(converted)
        val replace = intents.filterIsInstance<Intent.CRUD.Replace>().single()
        assertEquals(block.id, replace.target)
        assertEquals(
            Block.Prototype.Text(style = Block.Content.Text.Style.H2),
            replace.prototype
        )
    }
}
