package org.djbridge.mobile

import android.graphics.BitmapFactory
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.*
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.*

@Composable
fun Account(s: Session, b: Bridge, close: () -> Unit) {
    val client = remember { AccountClient() }
    val station = remember { s.station }
    val scope = rememberCoroutineScope()
    var account by remember { mutableStateOf("") }
    var password by remember { mutableStateOf("") }
    var code by remember { mutableStateOf("") }
    var otp by remember { mutableStateOf("") }
    var image by remember { mutableStateOf<ImageBitmap?>(null) }
    var busy by remember { mutableStateOf("") }
    var second by remember { mutableStateOf(false) }
    var problem by remember { mutableStateOf("") }
    var items by remember { mutableStateOf<List<Owned>>(emptyList()) }
    var selected by remember { mutableStateOf<Owned?>(null) }
    fun run(load: Boolean) {
        if (busy.isNotEmpty()) return
        busy = if (load) "正在获取验证码…" else "正在登录…"
        problem = ""
        image = null
        val verify = second
        second = false
        val params = listOf(account.trim(), password, code, if (verify) otp else "")
        code = ""
        otp = ""
        scope.launch {
            try {
                if (load) {
                    image =
                        withContext(Dispatchers.IO) {
                            val data = client.image()
                            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                            BitmapFactory.decodeByteArray(data, 0, data.size, bounds)
                            check(bounds.outWidth in 1..2048 && bounds.outHeight in 1..2048)
                            BitmapFactory.decodeByteArray(data, 0, data.size).asImageBitmap()
                        }
                    b.event("授权", "已获取图形验证码")
                } else {
                    val devices =
                        withContext(Dispatchers.IO) {
                            client.signIn(params[0], params[1], params[2], params[3])
                        }
                    if (devices == null) {
                        second = true
                        problem = if (verify) "验证未通过，请核对验证码。" else "请填写 DJI 发送的验证码。"
                    } else {
                        items = devices
                        account = ""
                        b.event("授权", "账号内可授权设备数 ${items.size}")
                        if (items.isEmpty()) problem = "未找到可授权电源，请确认 DJI Home 已绑定此设备。"
                    }
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: LoginIssue) {
                problem = e.detail
            } catch (_: Exception) {
                problem = if (load) "无法获取验证码，请检查网络。" else "未能完成授权，请重试。"
                b.event("授权", "账号服务未完成请求")
            } finally {
                if (!load && !second) password = ""
                busy = ""
            }
        }
    }
    DisposableEffect(client) {
        run(true)
        onDispose { client.close() }
    }
    if (items.isEmpty()) {
        Group(footer = "通过社区客户端直连 DJI。密码和登录令牌不会保存。") {
            Entry(account, "邮箱或手机号", enabled = !second && busy != "正在登录…") { account = it }
            DividerLine()
            Entry(password, "密码", secret = true, enabled = busy != "正在登录…") { password = it }
            if (second) {
                DividerLine()
                Entry(otp, "邮箱验证码", number = true) { otp = it }
            } else
                image?.let {
                    DividerLine()
                    Row(verticalAlignment = androidx.compose.ui.Alignment.CenterVertically) {
                        Box(Modifier.weight(1f)) { Entry(code, "图形验证码") { code = it } }
                        Image(
                            it,
                            "更换验证码",
                            Modifier.padding(end = 16.dp).size(122.dp, 48.dp).clickable {
                                run(true)
                            },
                        )
                    }
                }
        }
        Group(footer = problem) {
            when {
                busy.isNotEmpty() -> Loading(busy)
                second || image != null -> {
                    Action(
                        if (second) "验证" else "登录",
                        account.isNotBlank() &&
                            password.isNotEmpty() &&
                            (if (second) otp else code).isNotEmpty(),
                    ) {
                        run(false)
                    }
                    if (second) {
                        DividerLine()
                        Action("重新登录") { run(true) }
                    }
                }
                else -> Action("重新获取验证码") { run(true) }
            }
        }
    } else
        Group("选择已绑定的电源") {
            items.forEachIndexed { i, it ->
                if (i > 0) DividerLine()
                Label(it.label, if (it.suffix.isNotEmpty()) "尾号 ${it.suffix}" else "") {
                    selected = it
                }
            }
        }
    selected?.let { item ->
        Confirm(
            if (s.supportsStore) "验证并保存到 DJBridge？" else "验证并保存到本机？",
            item.label + if (item.suffix.isEmpty()) "" else " · ${item.suffix}",
            "验证",
            dismiss = { selected = null },
        ) {
            if (b.session === s && s.phase == Phase.KEY && s.station == station)
                s.authorize(item.key)
            close()
        }
    }
}
