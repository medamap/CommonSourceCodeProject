"""Complete source IR/provider checks and native atomic exchange safety.

Production source checks are read-only. Transaction tests use disposable trees.
"""
import copy
import json
import os
from pathlib import Path
import socket
import tempfile
import unittest

from tools.neocscp.canonical import Refusal, canonical, sha
from tools.neocscp.closed_profile import build_closed_profile, validate_closed_profile, validate_preprocessed_equivalence
from tools.neocscp.config_projection import validate_schema, validate_output, selected_ledger
from tools.neocscp.generation_transaction import add_config_transaction, inspect_resource_generation
from tools.neocscp.guarded_config import build_ir, validate_ir, project
from tools.neocscp.source import Snapshot

ROOT = Path(__file__).resolve().parents[3]
IDENTITY = {'platform':'wasm','frontend':'gui','machine':'x1turbo'}
GEN = 'NeoCSCP/src/wasm/x1turbo'


class TransactionTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.target = self.root/GEN
        (self.target/'src/res').mkdir(parents=True)
        self.header = b'#define FIXTURE_ONLY 17\n'
        (self.target/'src/res/resource.h').write_bytes(self.header)
        self.manifest = canonical({'identity':IDENTITY,'adoption_performed':False,'output_sha256':{'src/res/resource.h':sha(self.header)}})
        (self.target/'resource-generation-manifest.json').write_bytes(self.manifest)
        self.expected = sha(self.manifest)
        self.additions = {'src/config.h':b'/* fixture-only */\n', 'src/config.cpp':b'/* fixture-only */\n', 'generation-manifest.json':b'{}\n'}

    def tearDown(self):
        self.tmp.cleanup()

    def call(self, **kw):
        return add_config_transaction(self.root,IDENTITY,self.expected,self.additions,lambda:None,**kw)

    def assert_preserved(self):
        self.assertEqual((self.target/'src/res/resource.h').read_bytes(), self.header)
        self.assertEqual((self.target/'resource-generation-manifest.json').read_bytes(), self.manifest)
        self.assertFalse((self.target/'src/config.cpp').exists())
        self.assertFalse((self.target.parent/'.publish-lock').exists())
        self.assertEqual(list(self.target.parent.glob('.config-staging-*')),[])

    def test_native_atomic_exchange_and_repeat_refusal(self):
        result = self.call()
        self.assertEqual(result['transaction'],'atomic-directory-exchange')
        self.assertEqual((self.target/'src/res/resource.h').read_bytes(),self.header)
        self.assertEqual((self.target/'resource-generation-manifest.json').read_bytes(),self.manifest)
        for name,value in self.additions.items():self.assertEqual((self.target/name).read_bytes(),value)
        with self.assertRaises(Refusal):self.call()

    def test_unrelated_empty_directory_rejected_and_preserved(self):
        extra=self.target/'do-not-remove';extra.mkdir()
        with self.assertRaises(Refusal):self.call()
        self.assertTrue(extra.is_dir());self.assert_preserved()

    def test_fifo_rejected_without_opening_and_preserved(self):
        extra=self.target/'do-not-open';os.mkfifo(extra)
        before=extra.lstat()
        with self.assertRaises(Refusal):self.call()
        self.assertEqual(extra.lstat().st_ino,before.st_ino);self.assert_preserved()

    def test_socket_rejected_and_preserved(self):
        # macOS Unix socket path length requires a short disposable /tmp path.
        with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
            destination=self.target/'socket';destination.symlink_to(tmp)
            with self.assertRaises(Refusal):self.call()
            self.assertTrue(destination.is_symlink());self.assert_preserved()
        destination.unlink()
        s=socket.socket(socket.AF_UNIX)
        short='/tmp/tem0049-'+str(os.getpid())+'.sock'
        try:
            s.bind(short);os.rename(short,self.target/'special-socket')
            with self.assertRaises(Refusal):self.call()
            self.assertTrue((self.target/'special-socket').exists());self.assert_preserved()
        finally:
            s.close()
            if os.path.exists(short):os.unlink(short)

    def test_stale_resource_manifest_and_payload(self):
        for name in ('resource-generation-manifest.json','src/res/resource.h'):
            path=self.target/name;old=path.read_bytes();path.write_bytes(old+b' ')
            with self.assertRaises(Refusal):self.call()
            self.assertEqual(path.read_bytes(),old+b' ')
            path.write_bytes(old)
        self.assert_preserved()

    def test_recheck_failure_and_late_unrelated_node_preserved(self):
        def failure():raise Refusal('FIXTURE_FAILURE','before exchange')
        with self.assertRaises(Refusal):self.call(before_exchange=failure)
        self.assert_preserved()
        def add(): (self.target/'late-directory').mkdir()
        with self.assertRaises(Refusal):self.call(before_exchange=add)
        self.assertTrue((self.target/'late-directory').is_dir());self.assert_preserved()

    def test_headless_and_path_escape_refused(self):
        for changed in ({**IDENTITY,'frontend':'headless'},{**IDENTITY,'platform':'../elsewhere'}):
            with self.assertRaises(Refusal):add_config_transaction(self.root,changed,self.expected,self.additions,lambda:None)
        self.assert_preserved()


class ActualConfigTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.snapshot=Snapshot(ROOT)
        base=ROOT/'persistent_datas/neo/wasm/gui/x1turbo'
        cls.binding=json.loads((base/'machine-binding.json').read_bytes())
        cls.inventory=json.loads((base/'config-inventory.json').read_bytes())
        cls.resource_profile=json.loads((ROOT/'persistent/resource-labels/finalized/profiles/wasm/gui/x1turbo.json').read_bytes())
        cls.profile=build_closed_profile(ROOT,cls.snapshot,cls.binding,cls.resource_profile)
        cls.irs=[build_ir(cls.snapshot,('src/'+n).encode()) for n in ('config.h','config.cpp')]
        cls.projections=[project(ir,cls.profile,cls.snapshot,GEN+'/src/'+n) for ir,n in zip(cls.irs,('config.h','config.cpp'))]
        cls.generated={'src/'+n:p['bytes'] for n,p in zip(('config.h','config.cpp'),cls.projections)}

    def test_closed_provider_profile_explicit_states_and_determinism(self):
        validate_schema('closed-config-profile',self.profile)
        checks=validate_closed_profile(ROOT,self.snapshot,self.binding,self.resource_profile,self.profile)
        self.assertEqual(checks['provider_files'],7)
        self.assertGreater(checks['known_macro_rows'],400)
        states=self.profile['macro_states']
        self.assertTrue(states['_X1TURBO']['defined'])
        for name in ('_X1TWIN','_X1TURBOZ','_USE_QT','_USE_AGAR','USE_SHARED_DLL','_WIN32','__ANDROID__','SOUND_RATE_DEFAULT'):
            self.assertFalse(states[name]['defined'],name)
            self.assertIn('closed declared providers',self.profile['macro_evidence'][name]['basis'])
        self.assertEqual(states['CONFIG_NAME']['value'],'"x1turbo"')
        self.assertEqual(states['USE_SOUND_VOLUME']['value'],'7')
        self.assertFalse(self.profile['old_14_profiles_modified'])

    def test_profile_tampering_refused(self):
        for mutate in (lambda p:p['macro_states']['_WIN32'].update(defined=True),
                       lambda p:p['provider_closure']['local_files'][0].update(sha256='0'*64),
                       lambda p:p['provider_closure']['compile_arguments'].append('-DINVENTED=1')):
            p=copy.deepcopy(self.profile);mutate(p)
            with self.assertRaises(Refusal):validate_closed_profile(ROOT,self.snapshot,self.binding,self.resource_profile,p)

    def test_full_coverage_function_control_and_ledger(self):
        for ir,p in zip(self.irs,self.projections):
            validate_schema('guarded-config-ir',ir);validate_ir(self.snapshot,ir);validate_output(ir,p)
        self.assertEqual(sum(ir['source_byte_count'] for ir in self.irs),45457)
        functions=[n['name'] for n in self.irs[1]['structural_nodes'] if n['kind']=='function']
        self.assertEqual(len(functions),7)
        self.assertIn('load_config',functions);self.assertIn('save_config',functions)
        self.assertIn(b'for(',self.generated['src/config.cpp'])
        ledger=selected_ledger(self.inventory,self.irs,self.projections)
        self.assertEqual(len(ledger['rows']),99+48+196)
        self.assertTrue(any(r['kind']=='ini-call' and r['selected'] for r in ledger['rows']))

    def test_ir_gap_value_structure_guard_and_schema_tampering_refused(self):
        for mutate in (lambda ir:ir['tokens'].pop(),
                       lambda ir:ir['tokens'][0]['evidence'].update(byte_end=0),
                       lambda ir:ir['structural_nodes'].pop(),
                       lambda ir:ir['tokens'][-1]['condition_ids'].append('invented')):
            ir=copy.deepcopy(self.irs[0]);mutate(ir)
            with self.assertRaises(Refusal):validate_ir(self.snapshot,ir)
        ir=copy.deepcopy(self.irs[0]);ir['invented']=True
        with self.assertRaises(Refusal):validate_schema('guarded-config-ir',ir)

    def test_generic_unconfigured_and_missing_key_refuse(self):
        for p in ({'macro_states':{}}, {'provider_closure':{'closed':True},'macro_states':{}}):
            with self.assertRaises(Refusal):project(self.irs[1],p,self.snapshot,GEN+'/src/config.cpp')

    def test_independent_expanded_tokens_and_equal_count_ini_mutation(self):
        checks=validate_preprocessed_equivalence(self.snapshot,self.binding,self.profile,self.generated,GEN)
        self.assertEqual(len(checks),2)
        self.assertGreater(checks[1]['token_count'],10000)
        bad=dict(self.generated)
        self.assertIn(b'"Frequency"',bad['src/config.cpp'])
        bad['src/config.cpp']=bad['src/config.cpp'].replace(b'"Frequency"',b'"Invented!"',1)
        with self.assertRaisesRegex(Refusal,'CONFIG_PREPROCESSED_TOKEN_MISMATCH'):
            validate_preprocessed_equivalence(self.snapshot,self.binding,self.profile,bad,GEN)

    def test_loop_body_mutation_refused(self):
        bad=dict(self.generated)
        old=bad['src/config.cpp']
        self.assertIn(b'i++',old)
        bad['src/config.cpp']=old.replace(b'i++',b'i--',1)
        with self.assertRaisesRegex(Refusal,'CONFIG_PREPROCESSED_TOKEN_MISMATCH'):
            validate_preprocessed_equivalence(self.snapshot,self.binding,self.profile,bad,GEN)


if __name__=='__main__':unittest.main()
