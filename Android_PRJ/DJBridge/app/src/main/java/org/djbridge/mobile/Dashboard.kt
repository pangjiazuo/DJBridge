package org.djbridge.mobile

import android.view.WindowManager
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.*
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.*
import androidx.compose.ui.draw.*
import androidx.compose.ui.geometry.*
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.*

enum class Page(val title: String) {
    HOME("首页"),
    RULES("自动化"),
    SETTINGS("设置"),
    DETAILS("设备信息"),
    POWER("电源设置"),
    ACCOUNT("DJI 账号"),
    LOGS("日志"),
    HISTORY("失败记录"),
    NETWORK("Wi-Fi 校时"),
    PAIR("绑定手机"),
}

@Composable
fun Dashboard(activity: MainActivity, b: Bridge) = Theme {
    var tab by rememberSaveable { mutableStateOf(Page.HOME) }
    var child by rememberSaveable { mutableStateOf<Page?>(null) }
    var editing by remember { mutableStateOf<Int?>(null) }
    val s = b.session
    val page = child ?: tab
    val online = s?.connected == true
    val board = s?.boardConnected == true
    val canEdit = s?.editable == true && !b.preview
    val engine = s?.engine
    fun navigate(to: Page) {
        if (to.ordinal < 3) {
            tab = to
            child = null
        } else child = to
    }
    fun back() {
        if (editing != null) editing = null else child = null
    }
    BackHandler(child != null || editing != null) { back() }
    LaunchedEffect(page, online, board, s?.phase) {
        if (!online) {
            editing = null
            if (page == Page.POWER) child = null
        }
        if (!board && page in listOf(Page.DETAILS, Page.NETWORK)) child = null
        if (page == Page.ACCOUNT && s?.phase != Phase.KEY) child = null
    }
    val secure = page == Page.ACCOUNT || page == Page.NETWORK || s?.phase == Phase.KEY
    DisposableEffect(secure) {
        if (secure) activity.window.addFlags(WindowManager.LayoutParams.FLAG_SECURE)
        onDispose { if (secure) activity.window.clearFlags(WindowManager.LayoutParams.FLAG_SECURE) }
    }
    if (editing != null && s != null && online) {
        Editor(s, editing!!) { back() }
    } else {
        Column(Modifier.fillMaxSize()) {
            val title =
                if (page == Page.HOME) (if (online) models[s?.model] else null) ?: "DJBridge"
                else page.title
            Row(
                Modifier.fillMaxWidth()
                    .padding(horizontal = 10.dp, vertical = 4.dp)
                    .heightIn(min = 46.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                if (child != null) {
                    Box(Modifier.weight(1f)) {
                        Tool(if (page == Page.ACCOUNT) "取消" else "‹ 返回") { back() }
                    }
                    Text(title, fontWeight = FontWeight.SemiBold, fontSize = 17.sp)
                } else if (page == Page.HOME && s?.phase == Phase.PAIRING)
                    Tool("取消") { b.disconnect() }
                Row(
                    Modifier.weight(1f),
                    horizontalArrangement = Arrangement.End,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Row(
                        Modifier.clip(CircleShape).background(paper),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        when (page) {
                            Page.HOME -> {
                                Tool("日志") { navigate(Page.LOGS) }
                                if (online)
                                    IconButton(
                                        onClick = { s?.refresh() },
                                        enabled = canEdit,
                                        modifier = Modifier.size(42.dp),
                                    ) {
                                        Icon(
                                            Icons.Default.Refresh,
                                            "刷新",
                                            tint = if (canEdit) blue else secondary.copy(.45f),
                                        )
                                    }
                                if (board)
                                    IconButton(
                                        onClick = { navigate(Page.DETAILS) },
                                        modifier = Modifier.size(42.dp),
                                    ) {
                                        Icon(Icons.Default.Info, "设备信息", tint = blue)
                                    }
                            }
                            Page.RULES ->
                                IconButton(
                                    onClick = { editing = -1 },
                                    modifier = Modifier.size(42.dp),
                                    enabled =
                                        s != null &&
                                            s.editable &&
                                            s.feature >= 5 &&
                                            s.rules.size < 6 &&
                                            s.targets.isNotEmpty(),
                                ) {
                                    Icon(
                                        Icons.Default.Add,
                                        "添加自动化",
                                        tint =
                                            if (
                                                s != null &&
                                                    s.editable &&
                                                    s.feature >= 5 &&
                                                    s.rules.size < 6 &&
                                                    s.targets.isNotEmpty()
                                            )
                                                blue
                                            else secondary.copy(.4f),
                                    )
                                }
                            Page.DETAILS -> Tool("完成") { back() }
                            Page.POWER -> Tool("刷新", canEdit) { s?.readOptions() }
                            Page.NETWORK ->
                                if (s != null && s.feature >= 8)
                                    Tool(
                                        "刷新",
                                        !b.preview &&
                                            s.engine.scanning.isEmpty() &&
                                            !s.engine.joining,
                                    ) {
                                        s.engine.scan("W")
                                    }
                            Page.LOGS -> ClearLogs(b)
                            Page.HISTORY -> if (engine != null) ClearFaults(engine)
                            else -> Unit
                        }
                    }
                }
            }
            if (page == Page.LOGS) Logs(activity, b, Modifier.weight(1f))
            else
                key(page) {
                    Column(
                        Modifier.weight(1f)
                            .verticalScroll(rememberScrollState())
                            .padding(horizontal = 20.dp)
                            .padding(top = if (child == null) 0.dp else 14.dp, bottom = 30.dp),
                        verticalArrangement = Arrangement.spacedBy(24.dp),
                    ) {
                        if (child == null)
                            Text(
                                title,
                                fontWeight = FontWeight.Bold,
                                fontSize = 33.sp,
                                lineHeight = 39.sp,
                                letterSpacing = (-.7).sp,
                            )
                        when (page) {
                            Page.HOME -> Home(activity, b, s, ::navigate)
                            Page.SETTINGS -> Settings(b, s, ::navigate)
                            Page.RULES ->
                                Automations(b, s, { navigate(Page.HOME) }) { editing = it }
                            Page.PAIR -> Pairing(b) { navigate(Page.HOME) }
                            Page.HISTORY -> History(engine)
                            Page.NETWORK -> if (s != null) Network(s, b.preview)
                            Page.DETAILS -> if (s != null) Details(b, s)
                            Page.POWER -> if (s != null) PowerSettings(s, canEdit)
                            Page.ACCOUNT -> if (s != null) Account(s, b) { back() }
                            else -> Unit
                        }
                    }
                }
            if (child == null) Tabs(tab, ::navigate)
        }
    }
    if (b.popup.isNotEmpty())
        Confirm(b.popup, ok = "好", cancel = "", dismiss = { b.popup = "" }) { b.popup = "" }
    else if (engine != null && engine.alert.isNotEmpty())
        Confirm(
            "自动化执行失败",
            engine.alert,
            "查看记录",
            cancel = "知道了",
            dismiss = { engine.acknowledge() },
        ) {
            engine.acknowledge()
            editing = null
            tab = Page.SETTINGS
            child = Page.HISTORY
        }
}

@Composable
private fun Tabs(selected: Page, select: (Page) -> Unit) {
    Row(
        Modifier.padding(horizontal = 20.dp, vertical = 9.dp)
            .fillMaxWidth()
            .shadow(8.dp, CircleShape)
            .background(paper, CircleShape)
            .padding(5.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        for (tab in listOf(Page.HOME, Page.RULES, Page.SETTINGS)) {
            val active = selected == tab
            val color = if (active) blue else ink
            Column(
                Modifier.weight(1f)
                    .clip(CircleShape)
                    .background(if (active) faint else Color.Transparent)
                    .clickable(role = Role.Tab) { select(tab) }
                    .padding(vertical = 6.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                when (tab) {
                    Page.HOME -> Icon(Icons.Default.Home, null, Modifier.size(26.dp), color)
                    Page.SETTINGS -> Icon(Icons.Default.Settings, null, Modifier.size(26.dp), color)
                    else -> {
                        val hand = paper
                        Canvas(Modifier.size(26.dp)) {
                            drawCircle(color, size.width * .42f)
                            drawLine(
                                hand,
                                center,
                                Offset(center.x, size.height * .23f),
                                2.dp.toPx(),
                                StrokeCap.Round,
                            )
                            drawLine(
                                hand,
                                center,
                                Offset(size.width * .69f, size.height * .59f),
                                2.dp.toPx(),
                                StrokeCap.Round,
                            )
                        }
                    }
                }
                Text(
                    tab.title,
                    color = color,
                    fontSize = 11.sp,
                    lineHeight = 15.sp,
                    fontWeight = FontWeight.SemiBold,
                )
            }
        }
    }
}

@Composable
fun PowerIcon(on: Boolean, unlocked: Boolean) {
    val color = if (on) Color.White else secondary
    if (!unlocked) Icon(Icons.Default.Lock, "只读", Modifier.size(18.dp), color)
    else
        Canvas(Modifier.size(18.dp)) {
            val width = 2.dp.toPx()
            drawArc(
                color,
                -55f,
                290f,
                false,
                Offset(size.width * .1f, size.height * .12f),
                Size(size.width * .8f, size.height * .8f),
                style = Stroke(width, cap = StrokeCap.Round),
            )
            drawLine(color, Offset(center.x, size.height * .045f), center, width, StrokeCap.Round)
        }
}
