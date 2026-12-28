package org.djbridge.mobile

import java.net.URL
import java.net.URLEncoder
import java.util.Base64
import java.util.UUID
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec
import javax.net.ssl.HttpsURLConnection
import org.json.JSONObject

// Android port of the project's vendored ha-dji-power-ble account flow (see LICENSE.upstream).
class Owned(val label: String, val suffix: String, val key: String)

class LoginIssue(val detail: String) : Exception()

class AccountClient {
    private val userAgent = "DJIHome/1.5.16 (Android)"
    private val root = "https://account.dji.com/apis/apprest/v1/"

    private fun uuid() = UUID.randomUUID().toString().replace("-", "")

    private val deviceId = "dji-home-" + uuid().take(16)
    private var nonce = ""
    private var ticket = ""
    @Volatile private var active: HttpsURLConnection? = null
    @Volatile private var closed = false

    fun close() {
        closed = true
        ticket = ""
        active?.disconnect()
    }

    private fun headers(): Map<String, String> {
        val time = (System.currentTimeMillis() / 1000).toString()
        val fields =
            linkedMapOf(
                "AppId-Mc" to "cr-app",
                "ClientName-Mc" to "android-1.5.16",
                "DeviceId-Mc" to deviceId,
                "InvokeId-Mc" to "DeviceId-Mc$time${uuid().take(6)}",
                "Timestamp-Mc" to time,
            )
        val input = fields.entries.joinToString("") { it.key + it.value }.toByteArray()
        val mac = Mac.getInstance("HmacSHA1")
        mac.init(SecretKeySpec("43421d0a-c0bf-4467-9542-3159cc6000cb".toByteArray(), "HmacSHA1"))
        fields["Sign-Mc"] = Base64.getEncoder().encodeToString(mac.doFinal(input))
        fields["X-Risk-Version"] = "1.0"
        fields["X-DJI-SDK-Version"] = "1.0.0"
        return fields
    }

    private fun request(
        url: String,
        headers: Map<String, String>,
        form: Map<String, String>? = null,
    ): ByteArray {
        val conn = URL(url).openConnection() as HttpsURLConnection
        active = conn
        try {
            check(!closed)
            conn.instanceFollowRedirects = false
            conn.useCaches = false
            conn.connectTimeout = 16000
            conn.readTimeout = 20000
            conn.setRequestProperty("User-Agent", userAgent)
            conn.setRequestProperty("Accept", "application/json")
            headers.forEach { (k, v) -> conn.setRequestProperty(k, v) }
            if (form != null) {
                val data =
                    form.entries
                        .joinToString("&") { it.key + "=" + URLEncoder.encode(it.value, "UTF-8") }
                        .toByteArray()
                conn.requestMethod = "POST"
                conn.doOutput = true
                conn.setFixedLengthStreamingMode(data.size)
                conn.setRequestProperty("Content-Type", "application/x-www-form-urlencoded")
                conn.outputStream.use { it.write(data) }
                data.fill(0)
            }
            check(
                conn.responseCode == 200 &&
                    conn.url.toString() == url &&
                    conn.contentLength <= 2000000
            )
            val out = java.io.ByteArrayOutputStream()
            conn.inputStream.use { stream ->
                val buf = ByteArray(8192)
                while (true) {
                    val n = stream.read(buf)
                    if (n < 0) break
                    check(!closed && n + out.size() <= 2000000)
                    out.write(buf, 0, n)
                }
            }
            check(out.size() > 0)
            return out.toByteArray()
        } finally {
            conn.disconnect()
            active = null
        }
    }

    fun image(): ByteArray {
        nonce = uuid()
        ticket = ""
        return request(root + "vcode?srandom=$nonce", headers())
    }

    private fun post(action: String, params: Map<String, String>) =
        JSONObject(request(root + action, headers(), params).decodeToString())

    /** A null result means the server requested a second verification step. */
    fun signIn(account: String, password: String, captcha: String, otp: String): List<Owned>? {
        if (otp.isEmpty()) {
            val check =
                post(
                    "validate_captcha",
                    mapOf(
                        "captchaType" to "imageCaptcha",
                        "captchaModule" to "AppLogin",
                        "verificationCode" to captcha,
                        "srandom" to nonce,
                    ),
                )
            if (check.optInt("code", -1) != 0) throw LoginIssue("图形验证码有误，请重新获取。")
            ticket = check.getJSONObject("data").getString("captchaTicket")
        }
        check(ticket.isNotEmpty())
        val body =
            mutableMapOf("userName" to account, "password" to password, "captchaTicket" to ticket)
        if (otp.isNotEmpty()) {
            body["emailCode"] = otp
            body["verificationCode"] = otp
        }
        val reply = post("user_login", body)
        when (reply.optInt("code", -1)) {
            553,
            556 -> return null
            554,
            508 -> throw LoginIssue("请求过于频繁，请稍后重试。")
            0 -> Unit
            else -> throw LoginIssue("登录未通过，请核对账号和密码。")
        }
        ticket = ""
        val token = reply.getJSONObject("data").getString("token")
        check(token.isNotBlank())
        var success = false
        for (host in listOf("home-api", "home-api-vg", "home-api-hz")) {
            check(!closed)
            try {
                val data =
                    request(
                        "https://$host.djigate.com/app/api/v1/users/devices/list",
                        mapOf("x-member-token" to token),
                    )
                val items = devices(JSONObject(data.decodeToString()))
                success = true
                if (items.isNotEmpty()) return items
            } catch (_: Exception) {
                /* Regional tokens may only work at one of the listed hosts. */
            }
        }
        check(success)
        return emptyList()
    }

    companion object {
        fun devices(result: JSONObject) = buildList {
            val data = result.optJSONObject("data") ?: return@buildList
            for (key in listOf("dy_devices", "cr_devices")) {
                val devices = data.optJSONArray(key) ?: continue
                for (i in 0 until devices.length()) {
                    val item = devices.optJSONObject(i) ?: continue
                    val value = item.optJSONObject("pair_info")?.optString("pair_key") ?: continue
                    if (!value.matches(credential)) continue
                    val base = item.optJSONObject("base_info")
                    val name =
                        base
                            ?.optString("name")
                            .orEmpty()
                            .filterNot { it.isISOControl() }
                            .take(44)
                            .ifBlank { "DJI Power" }
                    val suffix =
                        base?.optString("sn").orEmpty().filter { it.isLetterOrDigit() }.takeLast(4)
                    add(Owned(name, suffix, value))
                }
            }
        }
    }
}
