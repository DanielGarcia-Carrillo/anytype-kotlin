package com.anytypeio.anytype.presentation.editor.editor.styling

import androidx.arch.core.executor.testing.InstantTaskExecutorRule
import com.anytypeio.anytype.core_models.Block
import com.anytypeio.anytype.core_models.Id
import com.anytypeio.anytype.core_models.Position
import com.anytypeio.anytype.core_models.restrictions.ObjectRestriction
import com.anytypeio.anytype.domain.block.interactor.Move
import com.anytypeio.anytype.presentation.editor.EditorViewModel
import com.anytypeio.anytype.presentation.editor.editor.EditorPresentationTestSetup
import com.anytypeio.anytype.presentation.editor.editor.actions.ActionItemType
import com.anytypeio.anytype.presentation.editor.editor.listener.ListenerType
import com.anytypeio.anytype.presentation.util.CoroutinesTestRule
import com.anytypeio.anytype.test_utils.MockDataFactory
import kotlin.test.assertEquals
import kotlinx.coroutines.ExperimentalCoroutinesApi
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.mockito.MockitoAnnotations
import org.mockito.kotlin.any
import org.mockito.kotlin.never
import org.mockito.kotlin.times
import org.mockito.kotlin.verifyBlocking

class EditorStyleToolbarIndentTest : EditorPresentationTestSetup() {

    @get:Rule
    val rule = InstantTaskExecutorRule()

    @OptIn(ExperimentalCoroutinesApi::class)
    @get:Rule
    val coroutineTestRule = CoroutinesTestRule()

    @Before
    fun setup() {
        MockitoAnnotations.openMocks(this)
        proceedWithDefaultBeforeTestStubbing()
        stubInterceptEvents()
        stubMove()
        stubUpdateText()
    }

    private fun text(
        style: Block.Content.Text.Style = Block.Content.Text.Style.BULLET,
        children: List<String> = emptyList()
    ) = Block(
        id = MockDataFactory.randomUuid(),
        fields = Block.Fields.empty(),
        children = children,
        content = Block.Content.Text(
            text = MockDataFactory.randomString(),
            marks = emptyList(),
            style = style
        )
    )

    private fun page(vararg children: Block) = Block(
        id = root,
        fields = Block.Fields.empty(),
        content = Block.Content.Smart,
        children = children.map { it.id }
    )

    /**
     * Opens the style toolbar for [block], as the style button of the block toolbar does.
     */
    private fun styleSingle(block: Block): EditorViewModel {
        val vm = buildViewModel()
        vm.onStart(id = root, space = defaultSpace)
        vm.onBlockFocusChanged(id = block.id, hasFocus = true)
        vm.onBlockToolbarStyleClicked()
        return vm
    }

    /**
     * Selects [blocks] and opens the style toolbar, as the style action of select mode does.
     */
    private fun styleMulti(vararg blocks: Block): EditorViewModel {
        val vm = buildViewModel()
        vm.onStart(id = root, space = defaultSpace)
        vm.onClickListener(ListenerType.LongClick(target = blocks.first().id))
        blocks.drop(1).forEach { vm.onTextInputClicked(target = it.id) }
        vm.onMultiSelectAction(ActionItemType.Style)
        return vm
    }

    private fun verifyMove(blocks: List<Id>, target: Id, position: Position) {
        verifyBlocking(move, times(1)) {
            async(
                params = Move.Params(
                    context = root,
                    targetContext = root,
                    targetId = target,
                    blockIds = blocks,
                    position = position
                )
            )
        }
    }

    private fun textToolbarState(vm: EditorViewModel): StyleToolbarState.Text {
        val state = vm.controlPanelViewState.value!!.styleTextToolbar
        return state.state as StyleToolbarState.Text
    }

    @Test
    fun `indent moves the styled block into the previous sibling`() {
        val a = text()
        val b = text()
        stubOpenDocument(listOf(page(a, b), a, b))

        val vm = styleSingle(b)
        vm.onStyleToolbarIndentClicked(isOutdent = false)

        verifyMove(blocks = listOf(b.id), target = a.id, position = Position.INNER)
        clearPendingCoroutines()
    }

    @Test
    fun `outdent moves the styled block below its parent`() {
        val child = text()
        val parent = text(children = listOf(child.id))
        stubOpenDocument(listOf(page(parent), parent, child))

        val vm = styleSingle(child)
        vm.onStyleToolbarIndentClicked(isOutdent = true)

        verifyMove(blocks = listOf(child.id), target = parent.id, position = Position.BOTTOM)
        clearPendingCoroutines()
    }

    @Test
    fun `the toolbar enables only the moves that the structure permits`() {
        val a = text()
        val b = text()
        stubOpenDocument(listOf(page(a, b), a, b))

        val first = styleSingle(a)
        assertEquals(
            expected = StyleToolbarState.Text(
                textStyle = Block.Content.Text.Style.BULLET,
                canIndent = false,
                canOutdent = false
            ),
            actual = textToolbarState(first)
        )

        val second = styleSingle(b)
        assertEquals(
            expected = StyleToolbarState.Text(
                textStyle = Block.Content.Text.Style.BULLET,
                canIndent = true,
                canOutdent = false
            ),
            actual = textToolbarState(second)
        )
        clearPendingCoroutines()
    }

    @Test
    fun `indent does nothing for the first child`() {
        val a = text()
        val b = text()
        stubOpenDocument(listOf(page(a, b), a, b))

        val vm = styleSingle(a)
        vm.onStyleToolbarIndentClicked(isOutdent = false)

        verifyBlocking(move, never()) { async(any()) }
        clearPendingCoroutines()
    }

    @Test
    fun `indent moves all selected siblings together`() {
        val a = text()
        val b = text()
        val c = text()
        stubOpenDocument(listOf(page(a, b, c), a, b, c))

        val vm = styleMulti(c, b)
        assertEquals(expected = true, actual = textToolbarState(vm).canIndent)
        vm.onStyleToolbarIndentClicked(isOutdent = false)

        verifyMove(blocks = listOf(b.id, c.id), target = a.id, position = Position.INNER)
        clearPendingCoroutines()
    }

    @Test
    fun `outdent ignores selected blocks nested in another selected block`() {
        val grandchild = text()
        val child = text(children = listOf(grandchild.id))
        val parent = text(children = listOf(child.id))
        stubOpenDocument(listOf(page(parent), parent, child, grandchild))

        val vm = styleMulti(child, grandchild)
        vm.onStyleToolbarIndentClicked(isOutdent = true)

        verifyMove(blocks = listOf(child.id), target = parent.id, position = Position.BOTTOM)
        clearPendingCoroutines()
    }

    @Test
    fun `indent does nothing when the selected blocks have different parents`() {
        val child = text()
        val a = text(children = listOf(child.id))
        val b = text()
        val c = text()
        stubOpenDocument(listOf(page(a, b, c), a, child, b, c))

        val vm = styleMulti(child, c)
        assertEquals(expected = false, actual = textToolbarState(vm).canIndent)
        vm.onStyleToolbarIndentClicked(isOutdent = false)

        verifyBlocking(move, never()) { async(any()) }
        clearPendingCoroutines()
    }

    @Test
    fun `indent does nothing when the object restricts blocks`() {
        val a = text()
        val b = text()
        stubOpenDocument(
            document = listOf(page(a, b), a, b),
            objectRestrictions = listOf(ObjectRestriction.BLOCKS)
        )

        val vm = styleSingle(b)
        assertEquals(expected = false, actual = textToolbarState(vm).canIndent)
        vm.onStyleToolbarIndentClicked(isOutdent = false)

        verifyBlocking(move, never()) { async(any()) }
        clearPendingCoroutines()
    }

    private fun clearPendingCoroutines() {
        coroutineTestRule.advanceTime(EditorViewModel.TEXT_CHANGES_DEBOUNCE_DURATION)
    }
}
