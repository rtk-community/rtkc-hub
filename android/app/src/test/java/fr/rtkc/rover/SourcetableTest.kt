package fr.rtkc.rover

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class SourcetableTest {
    private val table = """
        SOURCETABLE 200 OK
        CAS;caster.exemple.fr;2101;Exemple;RTK Community;0;FRA;45.00;3.00;0.0.0.0;0;http://exemple.fr
        STR;LOIN;Loin;RTCM 3.3;1004(1),1005(10);2;GPS+GLO;RTK Community;FRA;46.00;3.00;0;0;sNTRIP;none;B;N;9600;
        STR;NEAR;Base la plus proche;RTCM 3.3;;2;GPS;RTK Community;FRA;0.00;0.00;1;0;sNTRIP;none;B;N;9600;
        STR;PRES;Près;RTCM 3.3;1004(1);2;GPS;RTK Community;FRA;45.01;3.00;0;0;sNTRIP;none;B;N;9600;
        STR;COURT
        ENDSOURCETABLE
    """.trimIndent()

    @Test
    fun pointsDeMontageVirtuelsEnTetePuisParDistance() {
        val l = Sourcetable.sort(Sourcetable.parse(table), 45.0, 3.0)
        assertEquals(listOf("NEAR", "PRES", "LOIN"), l.map { it.mountpoint })
        assertNull(l[0].km)
        assertEquals(1.1, l[1].km!!, 0.05)
        assertEquals("PRES — Près — 1.1 km (RTCM 3.3)".replace("1.1", "%.1f".format(1.1)), l[1].label)
    }

    @Test
    fun sansPositionOrdreAlphabetique() {
        val l = Sourcetable.sort(Sourcetable.parse(table), null, null)
        assertEquals(listOf("NEAR", "LOIN", "PRES"), l.map { it.mountpoint })
    }
}
