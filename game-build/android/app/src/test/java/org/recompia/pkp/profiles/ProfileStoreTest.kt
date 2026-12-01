// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.recompia.pkp.ui.Ini
import java.io.File
import java.nio.file.Files

/**
 * The players' files against folders the PC launcher wrote (src/test/resources/fixtures: made by launcher/src-tauri profile_store.rs
 * and profiles.rs themselves, a profiles.json of version 1 as the PC's own tests have it), so a game folder copied between a PC and a
 * phone keeps its players. pkp.ini is kept as pkp.ini.fixture (the repo ignores pkp.ini files).
 */
class ProfileStoreTest {
    private fun fixture(name: String): File {
        val src = File(javaClass.getResource("/fixtures/$name")!!.toURI())
        val d = Files.createTempDirectory("pkp-profiles-$name").toFile()
        src.copyRecursively(d)
        File(d, "pkp.ini.fixture").takeIf { it.isFile }?.renameTo(File(d, "pkp.ini"))
        return d
    }

    private fun empty(pkp: String = "", controls: String? = null): File {
        val d = Files.createTempDirectory("pkp-profiles").toFile()
        if (pkp.isNotEmpty()) File(d, "pkp.ini").writeText(pkp)
        if (controls != null) File(d, "controls.ini").writeText(controls)
        return d
    }

    private fun ini(d: File, path: String = "pkp.ini") = Ini.load(File(d, path))
    private fun text(d: File, path: String) = File(d, path).readText()
    private fun fixtureText(path: String) = File(javaClass.getResource("/fixtures/desktop/$path")!!.toURI()).readText()

    private val ids = listOf("default", "pfb9bba55", "p71816923")

    @Test fun a_pc_folder_reads_as_the_pc_wrote_it() {
        val d = fixture("desktop")
        val s = ProfileStore.load(d)
        assertEquals("pfb9bba55", s.active)
        assertEquals(ids, s.profiles.map { it.id })
        assertEquals(listOf("Ash", "Misty", "Ágata \"A\""), s.profiles.map { it.name })
        assertEquals("", s.get("default")!!.uid)
        assertEquals("1234567890abcdef1234567890abcdef", s.get("default")!!.netUid)
        assertEquals("fb9bba555c3aeddf5cc0828ed8163100", s.activeProfile.uid)
        assertEquals("pack/green", ProfileStore.launcherOf(d, "pfb9bba55")!!.getString("theme"))
        assertEquals(true, ProfileStore.launcherOf(d, "default")!!.getBoolean("discord_presence"))
    }

    @Test fun writing_a_pc_folder_back_changes_no_byte() {
        val d = fixture("desktop")
        ProfileStore.save(d, ProfileStore.load(d))
        assertEquals(fixtureText("profiles.json"), text(d, "profiles.json"))
        for (id in ids) assertEquals(fixtureText("profiles/$id/profile.json"), text(d, "profiles/$id/profile.json"))
        // pkp.ini already names the active player and every player has its files, as the PC wrote them: applying writes nothing
        val before = text(d, "pkp.ini")
        Profiles.applyActive(d, scopes)
        assertEquals(before, text(d, "pkp.ini"))
        for (id in ids) assertEquals(fixtureText("profiles/$id/player.ini"), text(d, "profiles/$id/player.ini"))
    }

    @Test fun the_players_copies_are_the_bytes_the_pc_makes() {
        val d = fixture("desktop")
        for (id in ids) File(d, "profiles/$id/player.ini").delete()
        Profiles.applyActive(d, scopes)
        for (id in ids) assertEquals(id, fixtureText("profiles/$id/player.ini"), text(d, "profiles/$id/player.ini"))
        assertEquals(fixtureText("pkp.ini.fixture"), text(d, "pkp.ini"))
    }

    @Test fun the_list_keeps_version_1_fields_for_an_older_launcher() {
        val index = JSONObject(fixtureText("profiles.json"))
        val list = index.getJSONArray("profiles")
        assertEquals(ids, (0 until list.length()).map { list.getJSONObject(it).getString("id") })
        assertEquals("pfb9bba55", index.getString("active"))
        // an older launcher writes version 1 back (no `version`): it is migrated again, the records keep their launcher values
        val d = fixture("desktop")
        File(d, "profiles.json").writeText(JSONObject().put("active", "default").put("profiles", list).toString())
        val s = ProfileStore.load(d)
        assertEquals("default", s.active)
        assertEquals(ids, s.profiles.map { it.id })
        assertEquals("pack/green", ProfileStore.launcherOf(d, "pfb9bba55")!!.getString("theme"))
        assertEquals(2, JSONObject(text(d, "profiles.json")).getInt("version"))
    }

    @Test fun a_rename_here_keeps_the_pc_launcher_values_and_the_pc_layout() {
        val d = fixture("desktop")
        PlayerChanges.rename(d, scopes, "pfb9bba55", "Misty Two")
        val expected = fixtureText("profiles/pfb9bba55/profile.json").replace("\"Misty\"", "\"Misty Two\"")
        assertEquals("the record is written as the PC writes it, its launcher values kept", expected, text(d, "profiles/pfb9bba55/profile.json"))
        assertEquals("Misty Two", ini(d).get("account", "nickname"))
        // a record with several launcher values keeps all of them (org.json's key order may differ off a phone)
        PlayerChanges.rename(d, scopes, "default", "Ashley")
        val rec = JSONObject(text(d, "profiles/default/profile.json"))
        fun fields(j: JSONObject) = j.keys().asSequence().associateWith { j.get(it) }
        assertEquals(fields(JSONObject(fixtureText("profiles/default/profile.json")).getJSONObject("launcher")), fields(rec.getJSONObject("launcher")))
        assertEquals("Ashley", rec.getString("nickname"))
        for (k in listOf("id", "name", "uid", "nickname", "net_uid")) assertTrue(k, rec.get(k) is String)
    }

    @Test fun switching_writes_the_same_pkp_ini_keys_as_the_pc() {
        val d = fixture("desktop")
        PlayerChanges.select(d, scopes, "default")
        val i = ini(d)
        assertEquals("the first player had no uid: the key is cleared, the runtime's built-in user plays the existing save", "", i.get("account", "uid"))
        assertEquals("Ash", i.get("account", "nickname"))
        assertEquals("1234567890abcdef1234567890abcdef", i.get("net", "uid"))
        assertEquals("profiles/default/controls.ini", i.get("play", "player_controls"))
        assertEquals("profiles/default/player.ini", i.get("play", "player_ini"))
        assertEquals("0", i.get("pkp", "render_override"))
        PlayerChanges.select(d, scopes, "p71816923")
        assertEquals("718169231cb810ad4e31ac5341024cf8", ini(d).get("account", "uid"))
        assertEquals("Ágata \"A\"", ini(d).get("account", "nickname"))
        assertEquals("p71816923", ProfileStore.load(d).active)
    }

    @Test fun a_version_1_list_moves_into_one_folder_per_profile() {
        val d = fixture("v1")
        File(d, "save").mkdirs()
        File(d, "save/coop-uid.txt").writeText("1234567890abcdef1234567890abcdef\r\n")
        val s = ProfileStore.load(d)
        assertEquals("p00112233", s.active)
        assertEquals(listOf("Ash", "Misty", "Brock"), s.profiles.map { it.name })
        val index = JSONObject(text(d, "profiles.json"))
        assertEquals(2, index.getInt("version"))
        assertEquals("version 1's list stays in it for an older launcher", "00112233445566778899aabbccddeeff",
            index.getJSONArray("profiles").getJSONObject(1).getString("uid"))
        assertEquals(3, index.getJSONArray("profiles").length())
        assertEquals("the first player keeps the install's Link Play uid", "1234567890abcdef1234567890abcdef", s.profiles[0].netUid)
        assertFalse(JSONObject(text(d, "profiles/default/profile.json")).has("launcher"))
        assertEquals("aaaabbbbccccddddeeeeffff00001111", s.profiles[1].netUid)
        val brock = s.profiles[2]
        assertTrue(brock.id, ProfileStore.safeId(brock.id) && brock.id.startsWith("p") && brock.id.length == 9)
        assertFalse(File(d, "evil").exists())
        assertEquals(s, ProfileStore.load(d))
    }

    @Test fun nothing_is_written_until_a_player_is_added() {
        val d = empty("[video]\nwidth = 1920\n")
        Profiles.applyActive(d, scopes)
        assertFalse(ProfileStore.exists(d))
        assertEquals("[video]\nwidth = 1920\n", text(d, "pkp.ini"))
        assertEquals(1, ProfileStore.load(d).profiles.size)
        assertFalse(File(d, "profiles").exists())
        // pointers left by a profiles.json deleted by hand go, nothing else changes
        File(d, "pkp.ini").writeText("[play]\nplayer_controls = profiles/p1/controls.ini\nplayer_ini = profiles/p1/player.ini\nfoo = 1\n[video]\nwidth = 1\n")
        Profiles.applyActive(d, scopes)
        assertEquals("[play]\nfoo = 1\n[video]\nwidth = 1\n", text(d, "pkp.ini"))
        val none = empty()
        Profiles.applyActive(none, scopes)
        assertFalse(File(none, "pkp.ini").exists())
    }

    @Test fun a_damaged_list_is_copied_aside_before_it_is_replaced_and_never_by_reading() {
        val d = empty("[account]\nnickname = Koi\n")
        File(d, "profiles.json").writeText("{\"active\":\"default\",\"profiles\":[")
        assertEquals(1, ProfileStore.load(d).profiles.size)
        assertTrue(d.list()!!.none { it.startsWith("profiles.json.damaged-") })
        Profiles.add(d, scopes, "Sam")
        val copies = d.listFiles()!!.filter { it.name.startsWith("profiles.json.damaged-") }
        assertEquals(1, copies.size)
        assertEquals("{\"active\":\"default\",\"profiles\":[", copies[0].readText())
        assertTrue(ProfileStore.load(d).profiles.any { it.name == "Sam" })
    }

    @Test fun names_and_ids_follow_the_pc_rules() {
        val d = empty("[account]\nnickname = Ash\n")
        for (bad in listOf("   ", "x".repeat(25), "a\nb")) assertTrue(runCatching { Profiles.add(d, scopes, bad) }.exceptionOrNull() is ProfileError)
        Profiles.add(d, scopes, "é".repeat(24))   // 24 characters, 48 bytes
        val s = Profiles.add(d, scopes, "Misty")
        assertEquals(ProfileError.Kind.NAME_TAKEN, (runCatching { Profiles.add(d, scopes, "MISTY") }.exceptionOrNull() as ProfileError).kind)
        Profiles.add(d, scopes, "Ä"); Profiles.add(d, scopes, "ä")   // ASCII case only, as on the PC
        val long = s.profiles.first { it.name.startsWith("é") }
        assertEquals(16, long.nickname.length)   // cut at 32 UTF-8 bytes
        val m = s.profiles.last()
        assertTrue(Profiles.isId(m.id) && m.id == "p" + m.uid.take(8))
        assertNotEquals(ProfileStore.BUILT_IN_UID, m.uid)
        assertTrue(m.uid.length == 32 && m.netUid.length == 32 && m.uid != m.netUid)
        assertEquals(ProfileError.Kind.FIRST_STAYS, (runCatching { Profiles.remove(d, scopes, "default") }.exceptionOrNull() as ProfileError).kind)
    }

    private val scopes = File(System.getProperty("recompia.repo")!!, "runtime/docs").let {
        PlayerScopes(File(it, "controls_schema.json").readText(), File(it, "pkp_ini_schema.json").readText())
    }

    private val controls = "# Recompia, play mode: controls and display.\n\n[meta]\ndefaults_rev = 7\n\n[mouse]\nyaw = 0.001\n\n" +
        "[pad]\ndeadzone = 0.2\ncontroller = 2\n\n[display]\nvsync = 1\n\n[tweaks]\nlanguage = French\n\n[bindings.play]\nMouse1 = btn_zr\n"

    @Test fun the_first_add_copies_the_first_player_its_keys_and_gives_the_new_one_the_defaults() {
        val pkp = "[fs]\nexefs = exefs\n[account]\nnickname = Ash\n[pkp]\ncamera_aim = 0\nrender_override = 0\n"
        val d = empty(pkp, controls)
        val s = PlayerChanges.add(d, scopes, "Misty")
        val misty = s.profiles.last()
        assertEquals("adding switches nobody", "default", s.active)
        val i = ini(d)
        assertEquals("copy, never move: pkp.ini keeps the first player's choice for an older release", "0", i.get("pkp", "camera_aim"))
        assertEquals("0", i.get("pkp", "render_override"))
        assertEquals("profiles/default/player.ini", i.get("play", "player_ini"))
        assertNull("no uid for the first player: the built-in user, as before", i.get("account", "uid"))
        assertEquals("0", ini(d, "profiles/default/player.ini").get("pkp", "camera_aim"))
        assertNull(ini(d, "profiles/default/player.ini").get("pkp", "render_override"))
        assertEquals("0.001", ini(d, "profiles/default/controls.ini").get("mouse", "yaw"))
        assertEquals("controls.ini byte for byte", controls, text(d, "controls.ini"))
        // the new player: the first player's controls, an empty player.ini (every extra at its ON default)
        assertEquals("0.001", ini(d, "profiles/${misty.id}/controls.ini").get("mouse", "yaw"))
        assertEquals("btn_zr", ini(d, "profiles/${misty.id}/controls.ini").get("bindings.play", "Mouse1"))
        assertEquals("", text(d, "profiles/${misty.id}/player.ini"))
        // what the game reads for each
        assertEquals("0", PlayerFiles.effectivePkp(d, scopes)!!.get("pkp", "camera_aim"))
        PlayerChanges.select(d, scopes, misty.id)
        assertNull("pkp.ini's copy is not read once player.ini is named", PlayerFiles.effectivePkp(d, scopes)!!.get("pkp", "camera_aim"))
        assertEquals("0", PlayerFiles.effectivePkp(d, scopes)!!.get("pkp", "render_override"))
        assertEquals(misty.uid, ini(d).get("account", "uid"))
        assertEquals("1", PlayerFiles.effectiveControls(d, scopes)!!.get("display", "vsync"))
    }

    @Test fun settings_go_to_the_file_the_pc_launcher_routes_them_to() {
        val d = empty("[pkp]\ncamera_aim = 1\n", controls)
        PlayerChanges.add(d, scopes, "Misty")
        val files = PlayerFiles.files(d)
        assertEquals(File(d, "profiles/default/player.ini"), files.ini)
        assertEquals(files.ini, PlayerFiles.route(files, scopes, PlayerFiles.Which.PKP, "pkp", "camera_aim"))
        assertNull(PlayerFiles.route(files, scopes, PlayerFiles.Which.PKP, "pkp", "render_override"))
        assertNull(PlayerFiles.route(files, scopes, PlayerFiles.Which.PKP, "net", "mode"))
        assertEquals(files.controls, PlayerFiles.route(files, scopes, PlayerFiles.Which.CONTROLS, "tweaks", "language"))
        assertEquals(files.controls, PlayerFiles.route(files, scopes, PlayerFiles.Which.CONTROLS, "pad", "rumble_scale"))
        assertNull(PlayerFiles.route(files, scopes, PlayerFiles.Which.CONTROLS, "pad", "controller"))
        assertNull(PlayerFiles.route(files, scopes, PlayerFiles.Which.CONTROLS, "display", "fps_limit"))
        PlayerFiles.applyTo(d, scopes, PlayerFiles.Which.PKP, files.ini!!, listOf(Triple("pkp", "camera_aim", "0")))
        assertEquals("0", PlayerFiles.effectivePkp(d, scopes)!!.get("pkp", "camera_aim"))
        assertEquals("a player's write goes only to the player's file", "1", ini(d).get("pkp", "camera_aim"))
        PlayerFiles.applyTo(d, scopes, PlayerFiles.Which.CONTROLS, files.controls!!, listOf(Triple("mouse", "yaw", "0.5")))
        assertEquals("0.5", PlayerFiles.effectiveControls(d, scopes)!!.get("mouse", "yaw"))
        assertEquals(controls, text(d, "controls.ini"))
        // without players nothing is routed
        val plain = empty("[pkp]\ncamera_aim = 0\n", controls)
        assertEquals(PlayerFiles.Files(), PlayerFiles.files(plain))
        assertEquals(controls, PlayerFiles.effectiveControls(plain, scopes)!!.text())
    }

    @Test fun removing_keeps_the_folder_and_falls_back_to_the_first_player() {
        val d = fixture("desktop")
        PlayerChanges.remove(d, scopes, "pfb9bba55")
        val s = ProfileStore.load(d)
        assertEquals("default", s.active)
        assertEquals(listOf("default", "p71816923"), s.profiles.map { it.id })
        assertTrue(File(d, "profiles/pfb9bba55/profile.json").isFile)
        assertEquals("", ini(d).get("account", "uid"))
    }

    @Test fun ini_parts_match_the_pc_split() {
        val i = Ini.parse(controls)
        val player = scopes.controlsPlayerPart(i).text()
        val shared = scopes.controlsSharedPart(i).text()
        for (l in listOf("defaults_rev = 7", "yaw = 0.001", "deadzone = 0.2", "language = French", "Mouse1 = btn_zr")) assertTrue(l, player.contains(l))
        assertFalse(player.contains("controller") || player.contains("[display]"))
        assertTrue(shared.startsWith("# Recompia") && shared.contains("controller = 2") && shared.contains("vsync = 1") && !shared.contains("yaw"))
        val j = Ini.parse("[a]\nx = 1\nx = 2\n")
        assertTrue(j.removeEvery("a", "x") && j.get("a", "x") == null)
    }
}
