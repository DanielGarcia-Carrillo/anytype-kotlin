package com.anytypeio.anytype.presentation.editor.editor

import androidx.arch.core.executor.testing.InstantTaskExecutorRule
import com.anytypeio.anytype.core_models.Block
import com.anytypeio.anytype.core_models.StubHeader
import com.anytypeio.anytype.core_models.StubParagraph
import com.anytypeio.anytype.core_models.StubTitle
import com.anytypeio.anytype.domain.block.interactor.UpdateText
import com.anytypeio.anytype.domain.block.interactor.TurnIntoStyle
import com.anytypeio.anytype.presentation.editor.editor.model.BlockView
import com.anytypeio.anytype.presentation.util.DefaultCoroutineTestRule
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.mockito.MockitoAnnotations
import org.mockito.kotlin.eq
import org.mockito.kotlin.inOrder
import org.mockito.kotlin.verifyNoInteractions

/**
 * A markdown shortcut typed at the start of a block that already has text,
 * such as "## " in front of "Hello", turns the block into the style of the
 * shortcut and keeps the text without the shortcut.
 */
class EditorMarkdownShortcutTest : EditorPresentationTestSetup() {

    @get:Rule
    val rule = InstantTaskExecutorRule()

    @OptIn(ExperimentalCoroutinesApi::class)
    @get:Rule
    val coroutineTestRule = DefaultCoroutineTestRule()

    @Before
    fun setup() {
        MockitoAnnotations.openMocks(this)
        proceedWithDefaultBeforeTestStubbing()
    }

    val title = StubTitle()
    val header = StubHeader(children = listOf(title.id))

    private fun givenDocument(vararg blocks: Block): List<Block> {
        val page = Block(
            id = root,
            fields = Block.Fields(emptyMap()),
            content = Block.Content.Smart,
            children = listOf(header.id) + blocks.map { it.id }
        )
        return listOf(page, header, title) + blocks
    }

    @Test
    fun `should turn block into h2 and strip the shortcut typed before existing text`() = runTest {

        // SETUP

        val block = StubParagraph(text = "Hello")

        stubInterceptEvents()
        stubOpenDocument(givenDocument(block))
        stubUpdateText()
        stubTurnIntoStyle()

        val vm = buildViewModel()

        vm.onStart(id = root, space = defaultSpace)

        advanceUntilIdle()

        // TESTING

        vm.onTextBlockTextChanged(
            BlockView.Text.Paragraph(
                id = block.id,
                text = "## Hello",
                cursor = 3
            )
        )

        advanceUntilIdle()

        val inOrder = inOrder(updateText, turnIntoStyle)
        inOrder.verify(updateText).invoke(
            params = eq(
                UpdateText.Params(
                    context = root,
                    target = block.id,
                    text = "Hello",
                    marks = emptyList()
                )
            )
        )
        inOrder.verify(turnIntoStyle).invoke(
            params = eq(
                TurnIntoStyle.Params(
                    context = root,
                    targets = listOf(block.id),
                    style = Block.Content.Text.Style.H2
                )
            )
        )
        verifyNoInteractions(replaceBlock)
    }
}
