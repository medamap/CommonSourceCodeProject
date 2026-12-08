"""Provider/state fixtures only; no fixture SDK is used for actual derivation."""
import pathlib,tempfile,unittest
from tools.neocscp.canonical import Refusal,unb64
from tools.neocscp.menu.authoring import Derivation,projection_profile
from tools.neocscp.menu.model import select
from tools.neocscp.menu.parser import parse_rc
from tools.neocscp.menu.schema import validate_schema

RC=b'''#include "afxres.h"
#undef APSTUDIO_READONLY_SYMBOLS
#if !defined(AFX_RESOURCE_DLL) || defined(AFX_TARG_ENU)
ID_MENU MENU
BEGIN
MENUITEM "ASCII", ID_ONE
END
#endif
'''
PRE=b'#define _WIN32 1\n#define RC_FIXTURE 1\n'
IDENTITY={'platform':'fixture','frontend':'gui','machine':'fixture'}
class AuthoringTests(unittest.TestCase):
    def setUp(self):self.t=tempfile.TemporaryDirectory();self.root=pathlib.Path(self.t.name).resolve();(self.root/'src').mkdir();(self.root/'src/test.rc').write_bytes(RC);(self.root/'src/afxres.h').write_bytes(b'#include <windows.h>\n#define IDC_STATIC (-1)\n')
    def tearDown(self):self.t.cleanup()
    def derive(self):
        d=Derivation(self.root,PRE,['src']);d.process('src/test.rc');return d,d.result('src/test.rc',IDENTITY)
    def test_actual_unresolved_include_does_not_invent_false(self):
        d,r=self.derive();m=r['macro_state_at_menu']['macros'];self.assertIsNone(m['AFX_RESOURCE_DLL']['defined']);self.assertIsNone(m['AFX_TARG_ENU']['defined']);self.assertIsNone(m['_WIN32']['defined']);self.assertEqual(r['status'],'derived-partial-provider-unresolved');self.assertFalse(m['APSTUDIO_READONLY_SYMBOLS']['defined']);self.assertEqual(m['IDC_STATIC']['value'],'(-1)');self.assertEqual(r['diagnostics'][0]['source_evidence']['line'],1)
        with self.assertRaisesRegex(Refusal,'RC_AUTHORING_PROVIDER_UNRESOLVED'):projection_profile(r)
    def test_closed_real_file_fixture_produces_selected_review(self):
        (self.root/'src/windows.h').write_bytes(b'#define AFX_RESOURCE_DLL 1\n#define AFX_TARG_ENU 1\n')
        d,r=self.derive();self.assertEqual(r['status'],'derived-closed-review');p=projection_profile(r,'fixture-only');validate_schema('authoring-profile',p);doc=parse_rc(b'src/test.rc',RC,'fixture');self.assertEqual(len(select(doc,p)[0]),1);self.assertFalse(r['product_authorized'])
    def test_closed_branch_false_preserved_as_empty_selection(self):
        (self.root/'src/windows.h').write_bytes(b'#define AFX_RESOURCE_DLL 1\n')
        d,r=self.derive();p=projection_profile(r,'fixture-only');self.assertEqual(select(parse_rc(b'src/test.rc',RC,'fixture'),p)[0],[])
    def test_local_shadow_provider_is_first_quoted_candidate(self):
        (self.root/'elsewhere').mkdir();(self.root/'elsewhere/afxres.h').write_bytes(b'#define AFX_TARG_ENU 1\n')
        d=Derivation(self.root,PRE,['elsewhere']);d.process('src/test.rc');r=d.result('src/test.rc',IDENTITY);self.assertEqual(r['provider_includes'][0]['target'],'src/afxres.h');self.assertEqual(r['status'],'derived-partial-provider-unresolved')
    def test_conditional_override_does_not_turn_unknown_into_known(self):
        (self.root/'src/afxres.h').write_bytes(b'#include <windows.h>\n#ifdef UNKNOWN\n#define AFX_TARG_ENU 1\n#endif\n')
        d,r=self.derive();self.assertIsNone(r['macro_state_at_menu']['macros']['AFX_TARG_ENU']['defined'])
    def test_source_undef_after_unknown_provider_is_known(self):
        (self.root/'src/test.rc').write_bytes(RC.replace(b'#undef APSTUDIO_READONLY_SYMBOLS',b'#undef APSTUDIO_READONLY_SYMBOLS\n#undef AFX_RESOURCE_DLL'))
        d,r=self.derive();self.assertFalse(r['macro_state_at_menu']['macros']['AFX_RESOURCE_DLL']['defined']);self.assertEqual(r['macro_state_at_menu']['active'],True);self.assertEqual(r['status'],'derived-partial-provider-unresolved')
    def test_stale_provider_bytes_rejected_before_publication(self):
        d,r=self.derive();(self.root/'src/afxres.h').write_bytes(b'changed')
        with self.assertRaisesRegex(Refusal,'STALE_INPUT'):d.frozen.check()
    def test_cannot_promote_fixture_derivation(self):
        (self.root/'src/windows.h').write_bytes(b'#define AFX_TARG_ENU 1\n');d,r=self.derive()
        with self.assertRaisesRegex(Refusal,'PRODUCT_POLICY_PENDING'):projection_profile(r,'production')
