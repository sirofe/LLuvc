package com.lluvc.app

import java.net.Inet4Address
import java.net.NetworkInterface

/**
 * 可访问地址枚举 —— 对应上游 NetworkAddresses。
 * 局域网优先（推荐），回环放最后。
 */
object NetworkAddresses {

    enum class AccessTier { LAN, OTHER, LOCAL }

    data class Endpoint(
        val label: String,
        val url: String,
        val host: String,
        val tier: AccessTier,
        val interfaceName: String,
    )

    fun enumerate(port: Int, channelNumbers: List<Int>): List<Endpoint> {
        if (port !in 1..65535) return emptyList()

        val hosts = mutableListOf<Triple<String, String, AccessTier>>()

        try {
            for (nif in NetworkInterface.getNetworkInterfaces()) {
                try {
                    if (!nif.isUp || nif.isLoopback) continue
                    for (addr in nif.inetAddresses) {
                        if (addr !is Inet4Address) continue
                        val ip = addr.hostAddress ?: continue
                        if (ip.startsWith("127.")) continue
                        if (ip.startsWith("169.254.")) continue

                        val tier = if (ip.startsWith("10.")) AccessTier.OTHER else AccessTier.LAN
                        hosts.add(Triple(ip, nif.name, tier))
                    }
                } catch (_: Throwable) {
                    // 单张网卡失败不影响其它
                }
            }
        } catch (_: Throwable) {
        }

        val result = mutableListOf<Endpoint>()
        val ordered = hosts.sortedWith(
            compareBy({ if (it.third == AccessTier.LAN) 0 else 1 }, { it.first })
        )

        val multi = channelNumbers.size > 1
        for ((ip, name, tier) in ordered) {
            for (ch in channelNumbers) {
                val prefix = if (multi) "相机 $ch · " else ""
                val suffix = if (tier == AccessTier.LAN) name else "$name（其他内网）"
                result.add(
                    Endpoint(
                        label = prefix + suffix,
                        url = "http://$ip:$port/stream/$ch.mjpg",
                        host = ip,
                        tier = tier,
                        interfaceName = name,
                    )
                )
            }
        }

        for (ch in channelNumbers) {
            val prefix = if (multi) "相机 $ch · " else ""
            result.add(
                Endpoint(
                    label = prefix + "仅本机",
                    url = "http://127.0.0.1:$port/stream/$ch.mjpg",
                    host = "127.0.0.1",
                    tier = AccessTier.LOCAL,
                    interfaceName = "loopback",
                )
            )
        }

        return result
    }
}
