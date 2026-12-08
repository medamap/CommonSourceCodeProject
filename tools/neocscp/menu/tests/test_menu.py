"""All synthetic approvals, labels and integers here are fixture-only."""
import copy,json,os,pathlib,subprocess,tempfile,unittest
from tools.neocscp.canonical import Refusal,canonical,sha
from tools.neocscp.menu.parser import parse_rc
from tools.neocscp.menu.oracle import verify_rc
from tools.neocscp.menu.model import validate,select,apply_overlays
from tools.neocscp.menu.generate import render,verify_generated,promotion_gate
from tools.neocscp.menu.transaction import publish,regular_tree
from tools.neocscp.menu.cli import project

SOURCE=b'''// MENUITEM "trap", ID_FAKE
#if !defined(AFX_RESOURCE_DLL) || defined(AFX_TARG_ENU)
#ifdef _WIN32
LANGUAGE LANG_ENGLISH, SUBLANG_ENGLISH_US
#pragma code_page(1252)
#endif
1 TEXTINCLUDE
BEGIN
 "ID MENU BEGIN MENUITEM ""trap"", ID_FAKE END"
END
IDR_MENU1 MENU DISCARDABLE
BEGIN
 POPUP "Root"
 BEGIN
  MENUITEM "A\\tB\\\"C", ID_ONE, CHECKED, GRAYED
#if FEATURE
  MENUITEM "same", ID_TWO
#else
  MENUITEM "same", ID_ONE
#endif
  MENUITEM SEPARATOR
 END
END
#endif
'''
IDENTITY={'platform':'fixture','frontend':'gui','machine':'fixture'}
def doc(src=SOURCE):return parse_rc(b'fixture/test.rc',src,'fixture-blob')
def profile(d,**macros):return {'kind':'rc-authoring-profile-v1','scope':'fixture-only','source_sha256':d['source_sha256'],'macros':{k:{'defined':v,'value':'1' if v else None,'evidence':'fixture-only'} for k,v in macros.items()}}
def overlays(nodes):
    out=[]
    for layer in ('machine','neo-common'):out.append({'layer':layer,'identity':IDENTITY,'base_digest':sha(canonical(nodes)),'status':'fixture-only','operations':[]})
    return out

class ParserTests(unittest.TestCase):
    def test_independent_traps(self):
        d=doc();self.assertEqual(verify_rc(d,SOURCE),5);self.assertEqual(len(d['menus']),1)
        self.assertEqual(d['nodes'][1]['label_utf8'],'A\tB"C');self.assertEqual(d['nodes'][1]['flags'],['CHECKED','GRAYED'])
    def test_menuex_fields_and_expression(self):
        s=b'ID_MENU MENUEX\nBEGIN\nPOPUP "P", 10, MFT_STRING, MFS_ENABLED, 20\nBEGIN\nMENUITEM "C", (ID_ONE + 1), MFT_STRING, MFS_CHECKED\nEND\nEND\n';d=doc(s);self.assertEqual(verify_rc(d,s),2);self.assertEqual(d['nodes'][1]['command_key'],'(ID_ONE + 1)');self.assertEqual(d['nodes'][0]['flags'],['10','MFT_STRING','MFS_ENABLED','20'])
        with self.assertRaisesRegex(Refusal,'INVALID_COMMAND_KEY'):validate(d['nodes'],[d['menus'][0]['id']])
    def test_same_count_substitution(self):
        d=doc();d['nodes'][1]['command_key']='ID_TWO'
        with self.assertRaises(Refusal):verify_rc(d,SOURCE)
    def test_order_trap(self):
        d=doc();d['nodes'][1],d['nodes'][2]=d['nodes'][2],d['nodes'][1]
        with self.assertRaises(Refusal):verify_rc(d,SOURCE)
    def test_duplicate_trap(self):
        d=doc();d['nodes'][2]=copy.deepcopy(d['nodes'][1])
        with self.assertRaises(Refusal):verify_rc(d,SOURCE)
    def test_guard_flag_parent_traps(self):
        for field,value in [('condition_ids',[]),('flags',[]),('parent_id','missing'),('ordinal',99),('menu_id','missing-resource'),('label_utf8','broken')]:
            d=doc();d['nodes'][1][field]=value
            with self.subTest(field=field),self.assertRaises(Refusal):verify_rc(d,SOURCE)
    def test_unknown_missing_key(self):
        d=doc()
        with self.assertRaisesRegex(Refusal,'UNKNOWN_CONDITION'):select(d,profile(d))
    def test_short_circuit_does_not_invent_macro(self):
        d=doc();nodes,_=select(d,profile(d,AFX_RESOURCE_DLL=False,FEATURE=True));self.assertEqual(len(nodes),4)
        self.assertFalse(any(n['command_key']=='ID_ONE' and n['label_utf8']=='same' for n in nodes))
    def test_else_explicit_false(self):
        d=doc();nodes,_=select(d,profile(d,AFX_RESOURCE_DLL=False,FEATURE=False));self.assertEqual(len(nodes),4);self.assertEqual(nodes[2]['command_key'],'ID_ONE')
    def test_stale_profile(self):
        d=doc();p=profile(d);p['source_sha256']='stale'
        with self.assertRaisesRegex(Refusal,'STALE_PROFILE'):select(d,p)
    def test_non_ascii_raw_without_loss(self):
        s=b'ID_MENU MENU\nBEGIN\nMENUITEM "\x82\xa0", ID_ONE\nEND\n';d=doc(s);self.assertIsNone(d['nodes'][0]['label_utf8']);verify_rc(d,s)
        with self.assertRaisesRegex(Refusal,'ENCODING_PROFILE'):select(d,profile(d))
        p=profile(d);p.update(code_page=932,code_page_evidence='fixture-explicit-cp932');nodes,_=select(d,p);self.assertEqual(nodes[0]['label_utf8'],'あ')
    def test_invalid_encoding_refused_raw_retained(self):
        d=doc(b'ID_MENU MENU\nBEGIN\nMENUITEM "\x82", ID_ONE\nEND\n');p=profile(d);p.update(code_page=932,code_page_evidence='fixture')
        with self.assertRaisesRegex(Refusal,'ENCODING_INVALID'):select(d,p)
        self.assertIsNotNone(d['raw_bytes_base64'])
    def test_unsupported_only_selected_menu_blocked(self):
        d=doc(b'ID_MENU MENU\nBEGIN\nWEIRD "x"\nEND\n');self.assertEqual(d['diagnostics'][0]['code'],'UNSUPPORTED_MENU_SYNTAX')
        with self.assertRaisesRegex(Refusal,'SOURCE_DIAGNOSTIC'):project(d,IDENTITY)
    def test_environment_and_id_tamper(self):
        d=doc();d['environment'][0]['expression_bytes_base64']=''
        with self.assertRaises(Refusal):verify_rc(d,SOURCE)
        d=doc();d['nodes'][1]['id']='invalid'
        with self.assertRaises(Refusal):verify_rc(d,SOURCE)
    def test_full_source_tamper(self):
        d=doc();d['raw_bytes_base64']=''
        with self.assertRaises(Refusal):verify_rc(d,SOURCE)

class SchemaTests(unittest.TestCase):
    def test_full_metaschema_and_fixture(self):
        from tools.neocscp.menu.schema import validate_schema
        d=doc();validate_schema('rc-ir',[d]);validate_schema('authoring-profile',profile(d));validate_schema('overlay',overlays(d['nodes']))
    def test_additional_property_rejected(self):
        from tools.neocscp.menu.schema import validate_schema
        d=doc();d['invented_approval']=True
        with self.assertRaisesRegex(Refusal,'MENU_SCHEMA'):validate_schema('rc-ir',[d])

class OverlayTests(unittest.TestCase):
    def setUp(self):self.d=doc();self.nodes=self.d['nodes'];self.roots=[self.d['menus'][0]['id']];self.defs={'ID_ONE','ID_TWO'}
    def op(self,kind='replace'):
        n=self.nodes[1]
        return {'op':kind,'target_id':n['id'],'expected_source_hash':n['evidence']['sha256'],'anchor_id':n['id'],'node':copy.deepcopy(n),'reason':'fixture','evidence_refs':['fixture']}
    def runop(self,op,mutate=None):
        o=overlays(self.nodes);o[0]['operations']=[op]
        if mutate:mutate(o)
        return apply_overlays(self.nodes,self.roots,o,self.defs,IDENTITY)
    def test_order(self):
        o=overlays(self.nodes)[::-1]
        with self.assertRaisesRegex(Refusal,'OVERLAY_ORDER'):apply_overlays(self.nodes,self.roots,o,self.defs,IDENTITY)
    def test_stale_target(self):
        op=self.op();op['expected_source_hash']='bad'
        with self.assertRaisesRegex(Refusal,'STALE_TARGET'):self.runop(op)
    def test_sparse_finalization_base_preserved(self):
        from tools.neocscp.menu.model import finalized_symbols
        labels={'labels':[{'symbol':'ID_ONE','definitions':[{'id':'one'}]},{'symbol':'ID_TWO','definitions':[{'id':'two'}]}]}
        catalog={'base_labelset_sha256':sha(canonical(labels)),'decisions':[{'definition_id':'two','action':'exclude'}]}
        self.assertEqual(finalized_symbols(labels,catalog),{'ID_ONE'})
    def test_stale_base(self):
        with self.assertRaisesRegex(Refusal,'STALE_OVERLAY'):self.runop(self.op(),lambda o:o[0].update(base_digest='bad'))
    def test_missing_target_anchor(self):
        for field in ('target_id','anchor_id'):
            op=self.op();op[field]='missing'
            with self.subTest(field=field),self.assertRaises(Refusal):self.runop(op)
    def test_duplicate_replace(self):
        op=self.op();o=overlays(self.nodes);o[0]['operations']=[op,op]
        with self.assertRaisesRegex(Refusal,'DUPLICATE_REPLACE'):apply_overlays(self.nodes,self.roots,o,self.defs,IDENTITY)
    def test_missing_definition(self):
        op=self.op();op['node']['command_key']='ID_UNKNOWN'
        with self.assertRaisesRegex(Refusal,'MISSING_DEFINITION'):self.runop(op)
    def test_orphan_cycle_reorder(self):
        for field,val in [('parent_id','missing'),('ordinal',200),('id',self.nodes[0]['id'])]:
            nodes=copy.deepcopy(self.nodes);nodes[1][field]=val
            with self.subTest(field=field),self.assertRaises(Refusal):validate(nodes,self.roots,self.defs)
        nodes=copy.deepcopy(self.nodes);nodes[0]['parent_id']=nodes[0]['id']
        with self.assertRaisesRegex(Refusal,'CYCLE'):validate(nodes,self.roots,self.defs)
    def test_fixture_removal_never_approved(self):
        with self.assertRaisesRegex(Refusal,'REMOVAL_POLICY'):self.runop(self.op('remove'))
    def test_insert_then_common_replace(self):
        op=self.op('insert');op['node']['id']='fixture-extra';op['position']='after';o=overlays(self.nodes);o[0]['operations']=[op]
        # Derive expected second-layer digest from the declared machine result.
        intermediate=copy.deepcopy(self.nodes);new=copy.deepcopy(op['node']);new['ordinal']=1
        for n in intermediate:
            if n['parent_id']==new['parent_id'] and n['ordinal']>=1:n['ordinal']+=1
        intermediate.append(new);o[1]['base_digest']=sha(canonical(intermediate));replace=copy.deepcopy(op);replace.update(op='replace',target_id='fixture-extra',anchor_id='fixture-extra',node=copy.deepcopy(new));replace['node']['label_utf8']='Common fixture';o[1]['operations']=[replace]
        result,_=apply_overlays(self.nodes,self.roots,o,self.defs,IDENTITY);self.assertEqual(result[-1]['label_utf8'],'Common fixture');verify_generated(render(result,self.d['menus']),result,self.d['menus'])

class GenerationTests(unittest.TestCase):
    def test_plain_all_branches_and_independent_output(self):
        d=doc();f=render(d['nodes'],d['menus']);self.assertEqual(verify_generated(f,d['nodes'],d['menus']),5)
        f['src/menu.cpp']=f['src/menu.cpp'].replace(b'ID_TWO',b'ID_BAD')
        with self.assertRaisesRegex(Refusal,'GENERATED_SOURCE_EQUALITY'):verify_generated(f,d['nodes'],d['menus'])
    def test_deterministic(self):
        d=doc();self.assertEqual(project(d,IDENTITY),project(d,IDENTITY))
    def test_product_policy_gate(self):
        d=doc();p=profile(d,AFX_RESOURCE_DLL=False,FEATURE=False);p.update(scope='production',approval_ref='fixture-test-only')
        with self.assertRaisesRegex(Refusal,'Q-MENU-01'):project(d,IDENTITY,p,mode='product')
    def test_authoring_gate_not_runtime_flags(self):
        with self.assertRaisesRegex(Refusal,'AUTHORING_PROFILE_REQUIRED'):project(doc(),IDENTITY,mode='product')
    def test_headless(self):
        with self.assertRaisesRegex(Refusal,'HEADLESS_NOT_AUTHORIZED'):promotion_gate(dict(IDENTITY,frontend='headless'),None,None,[],[])
    def test_fixture_consumer_cpp17(self):
        d=doc();f=render(d['nodes'],d['menus'])
        with tempfile.TemporaryDirectory() as td:
            root=pathlib.Path(td)
            for p,b in f.items():q=root/p;q.parent.mkdir(parents=True,exist_ok=True);q.write_bytes(b)
            consumer=root/'consumer.cpp';consumer.write_text('''#include "src/menu.h"
#include "menu.hpp"
#include <cassert>
struct Unavailable final : neo::ICommandTarget {
 neo::Result<neo::CommandState> query(const neo::CommandKey&) const override {return {{neo::ErrorCode::Unsupported,"fixture unavailable"},std::nullopt};}
 neo::Status invoke(const neo::CommandRequest&) override {return {neo::ErrorCode::Unsupported,"fixture unavailable"};}
};
int main(){auto b=neo::menu_data::begin();auto e=neo::menu_data::end();assert(e-b==5);assert(b[1].command.value=="ID_ONE");assert(b[1].label=="A\\tB\\\"C");Unavailable u;assert(!u.query({"ID_ONE"}).status.ok());assert(!u.invoke({}).ok());}
''')
            includes=pathlib.Path('datastore/m4/TEM-0026/proposed/include/neo').resolve()
            p=subprocess.run(['/usr/bin/clang++','-std=c++17','-Wall','-Wextra','-Werror','-I'+str(includes),str(consumer),str(root/'src/menu.cpp'),'-o',str(root/'consumer')],capture_output=True)
            self.assertEqual(p.returncode,0,p.stderr.decode());subprocess.run([str(root/'consumer')],check=True)

class TransactionTests(unittest.TestCase):
    def setUp(self):self.temp=tempfile.TemporaryDirectory();self.root=pathlib.Path(self.temp.name).resolve();self.target=self.root/'target';self.input=self.root/'source';self.input.write_bytes(b'source');self.inputs={'source':sha(b'source')}
    def tearDown(self):self.temp.cleanup()
    def pub(self,payload,expected=None,hook=None):return publish(self.target,payload,expected,self.inputs,self.root,hook)
    def test_atomic_preserve_five(self):
        payload={n:b'accepted' for n in ['src/config.h','src/config.cpp','src/res/resource.h','generation-manifest.json','resource-generation-manifest.json']};expected=self.pub(payload);new=dict(payload,**{'src/menu.h':b'menu','src/menu.cpp':b'plain','menu-generation-manifest.json':b'new'})
        self.pub(new,expected);self.assertEqual({k:(self.target/k).read_bytes() for k in payload},payload)
    def test_stale_input_no_mutation(self):
        expected=self.pub({'old':b'old'});self.input.write_bytes(b'changed')
        with self.assertRaisesRegex(Refusal,'STALE_INPUT'):self.pub({'new':b'new'},expected)
        self.assertEqual(regular_tree(self.target),expected)
    def test_recheck_failure_preserves(self):
        expected=self.pub({'old':b'old'})
        with self.assertRaisesRegex(Refusal,'STALE_INPUT'):self.pub({'new':b'new'},expected,lambda:self.input.write_bytes(b'changed'))
        self.assertEqual(regular_tree(self.target),expected)
    def test_stale_target(self):
        expected=self.pub({'old':b'old'});(self.target/'old').write_bytes(b'changed')
        with self.assertRaisesRegex(Refusal,'STALE_TARGET'):self.pub({'new':b'new'},expected)
        self.assertEqual((self.target/'old').read_bytes(),b'changed')
    def test_unrelated_file_empty_dir_symlink_fifo(self):
        for kind in ('file','dir','symlink','fifo'):
            with self.subTest(kind=kind):
                if self.target.exists():__import__('shutil').rmtree(self.target)
                expected=self.pub({'old':b'old'});p=self.target/'extra'
                if kind=='file':p.write_bytes(b'keep')
                elif kind=='dir':p.mkdir()
                elif kind=='symlink':p.symlink_to(self.input)
                else:os.mkfifo(p)
                with self.assertRaises(Refusal):self.pub({'new':b'new'},expected)
                self.assertTrue(p.exists() or p.is_symlink());self.assertEqual((self.target/'old').read_bytes(),b'old')
    def test_lock(self):
        (self.root/'.target.menu-lock').write_bytes(b'lock')
        with self.assertRaisesRegex(Refusal,'PUBLISH_LOCK'):self.pub({'new':b'new'})
        self.assertFalse(self.target.exists())
    def test_parent_symlink_and_path_escape(self):
        for name in ('../escape','/escape'):
            with self.assertRaisesRegex(Refusal,'OUTPUT_PATH'):self.pub({name:b'bad'})
        dest=self.root/'actual';dest.mkdir();link=self.root/'link';link.symlink_to(dest)
        with self.assertRaisesRegex(Refusal,'UNSAFE_PARENT'):publish(link/'target',{'x':b'x'},None,self.inputs,self.root)
if __name__=='__main__':unittest.main()
