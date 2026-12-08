"""Operator-measured invariants. Every authority record here is fixture-only."""
import copy,json,os,pathlib,socket,tempfile,unittest
from unittest.mock import patch
from tools.neocscp.canonical import Refusal,canonical,sha
from tools.neocscp.menu import inventory,cli
from tools.neocscp.menu.model import validate,apply_overlays
from tools.neocscp.menu.generate import promotion_gate
from tools.neocscp.menu.authority import checked_binding
from tools.neocscp.menu.inputs import FrozenInputs
from tools.neocscp.menu.transaction import publish,expected_tree_bytes,regular_tree
from tools.neocscp.menu.tests.test_menu import doc,profile,overlays,IDENTITY,SOURCE

class DomainCorrections(unittest.TestCase):
    def test_exact_integer_ordinals(self):
        for value in (False,True,-1,2**53,1.0):
            d=doc();d['nodes'][0]['ordinal']=value
            with self.subTest(value=value),self.assertRaisesRegex(Refusal,'ORDINAL'):validate(d['nodes'],[d['menus'][0]['id']])
    def test_cross_layer_double_replace_valid_both_base_digests(self):
        d=doc();nodes=d['nodes'];o=overlays(nodes);n=nodes[1]
        def operation(label):
            new=copy.deepcopy(n);new['label_utf8']=label
            return dict(op='replace',target_id=n['id'],expected_source_hash=n['evidence']['sha256'],anchor_id=n['id'],node=new,reason='fixture',evidence_refs=['fixture'])
        o[0]['operations']=[operation('machine')]
        intermediate=copy.deepcopy(nodes);intermediate[1]=copy.deepcopy(o[0]['operations'][0]['node'])
        o[1]['base_digest']=sha(canonical(intermediate));o[1]['operations']=[operation('common')]
        with self.assertRaisesRegex(Refusal,'DUPLICATE_REPLACE'):apply_overlays(nodes,[d['menus'][0]['id']],o,{'ID_ONE','ID_TWO'},IDENTITY)
    def test_self_declared_two_layer_approval_does_not_grant_authority(self):
        d=doc();p=profile(d);p.update(scope='production',approval_ref='nonexistent',authoring_include_evidence={'afxres.h':'placeholder'})
        o=overlays(d['nodes'])
        for x in o:x['status']='approved'
        policy={'status':'approved','approval_ref':'nonexistent','identity':IDENTITY,'commands':{k:{'query':'placeholder','invoke':'placeholder','evidence_refs':['fake']} for k in ('ID_ONE','ID_TWO')},'machine_extra_adoption':[],'authority':{'path':'nonexistent','sha256':'0'*64}}
        with self.assertRaisesRegex(Refusal,'Q-MENU-01'):promotion_gate(IDENTITY,p,policy,o,d['nodes'])

class FixtureAuthorityReader(unittest.TestCase):
    def test_pinned_path_hash_and_target(self):
        with tempfile.TemporaryDirectory() as td:
            root=pathlib.Path(td).resolve();(root/'ruling').write_bytes(b'fixture-only ruling');h=sha(b'fixture-only ruling');binding={'path':'ruling','sha256':h};store={'ruling':{'sha256':h,'targets':[IDENTITY]}}
            self.assertEqual(checked_binding(binding,IDENTITY,store,root)[0],{'ruling':h})
            with self.assertRaisesRegex(Refusal,'AUTHORITY_TARGET'):checked_binding(binding,dict(IDENTITY,machine='other'),store,root)
            (root/'ruling').write_bytes(b'stale')
            with self.assertRaisesRegex(Refusal,'STALE_AUTHORITY'):checked_binding(binding,IDENTITY,store,root)
    def test_unrecognized_and_path_escape(self):
        with self.assertRaisesRegex(Refusal,'Q-MENU-01'):checked_binding({'path':'ruling','sha256':'0'*64},IDENTITY,{},'/')
        with self.assertRaisesRegex(Refusal,'UNSAFE_PATH'):checked_binding({'path':'../ruling','sha256':'0'*64},IDENTITY,{},'/')

class PreReadSafety(unittest.TestCase):
    def setUp(self):self.tmp=tempfile.TemporaryDirectory();self.root=pathlib.Path(self.tmp.name).resolve();self.target=self.root/'target';self.target.mkdir();(self.target/'old').write_bytes(b'keep')
    def tearDown(self):self.tmp.cleanup()
    def test_unsafe_expected_keys_rejected_before_read(self):
        for name in ('../escape','/absolute','a/../old','a//old','./old','a\\old'):
            with self.subTest(name=name),patch('tools.neocscp.menu.inputs.safe_bytes') as reader:
                with self.assertRaisesRegex(Refusal,'UNSAFE_PATH'):cli.merge_expected(self.target,{'new':b'new'},{name:sha(b'x')},'raw-review')
                reader.assert_not_called()
    def test_special_nodes_and_unrelated_directory_before_any_read(self):
        for kind in ('fifo','symlink','socket','directory','file'):
            extra=self.target/'extra';sock=None
            if kind=='fifo':os.mkfifo(extra)
            elif kind=='symlink':extra.symlink_to(self.target/'old')
            elif kind=='socket':sock=socket.socket(socket.AF_UNIX);sock.bind(str(extra))
            elif kind=='directory':extra.mkdir()
            else:extra.write_bytes(b'unrelated')
            try:
                with self.subTest(kind=kind),patch('tools.neocscp.menu.inputs.safe_bytes') as reader:
                    with self.assertRaises(Refusal):cli.merge_expected(self.target,{'new':b'new'},{'old':sha(b'keep')},'raw-review')
                    reader.assert_not_called()
            finally:
                if sock:sock.close()
                if extra.is_dir() and not extra.is_symlink():extra.rmdir()
                else:extra.unlink()
    def test_five_existing_bytes_preserved(self):
        __import__('shutil').rmtree(self.target)
        five={p:b'accepted-'+p.encode() for p in ['src/config.h','src/config.cpp','src/res/resource.h','generation-manifest.json','resource-generation-manifest.json']}
        expected=publish(self.target,five,None,{},self.root)
        merged=cli.merge_expected(self.target,{'src/menu.h':b'new'},expected,'product')
        self.assertEqual({p:merged[p] for p in five},five)
        publish(self.target,merged,expected,{},self.root)
        self.assertEqual({p:(self.target/p).read_bytes() for p in five},five)

class FirstReadProvenance(unittest.TestCase):
    def test_profile_overlay_policy_and_producer_mutation_after_render(self):
        for changed in ('profile.json','overlays.json','policy.json','tool.py'):
            with self.subTest(changed=changed),tempfile.TemporaryDirectory() as td:
                root=pathlib.Path(td).resolve();d=doc();p=profile(d,AFX_RESOURCE_DLL=False,FEATURE=False)
                (root/'fixture').mkdir();(root/'fixture/test.rc').write_bytes(SOURCE);(root/'profile.json').write_bytes(canonical(p));(root/'overlays.json').write_bytes(canonical([]));(root/'policy.json').write_bytes(canonical({'fixture':'policy'}));(root/'tool.py').write_bytes(b'fixture producer')
                (root/'dataset').mkdir();(root/'dataset/rc-ir.json').write_bytes(canonical([d]));target=root/'target';old=publish(target,{'old':b'keep'},None,{},root);(root/'expected.json').write_bytes(canonical(old))
                frozen=FrozenInputs(root)
                for name in ('fixture/test.rc','profile.json','overlays.json','policy.json','tool.py','dataset/rc-ir.json','expected.json'):frozen.read(name)
                frozen.producer_hashes={'tool.py':frozen.hashes['tool.py']}
                def mutate():(root/changed).write_bytes(b'new bytes')
                with patch.object(cli,'ROOT',root),patch.object(cli,'generation_inputs',return_value=frozen),patch.object(cli,'producer',return_value=frozen.producer_hashes):
                    with self.assertRaisesRegex(Refusal,'STALE_INPUT'):cli.generate_to('fixture/test.rc',target,IDENTITY,root/'profile.json',root/'overlays.json',root/'policy.json',root/'expected.json',root/'dataset','selected-review',mutate)
                self.assertEqual(regular_tree(target),old)
                self.assertEqual(frozen.data[changed],{'tool.py':b'fixture producer'}.get(changed,canonical(p) if changed=='profile.json' else canonical([]) if changed=='overlays.json' else canonical({'fixture':'policy'})))

class AtomicInventory(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.root=pathlib.Path(self.tmp.name).resolve();self.target=self.root/'bundle'
        (self.root/'fixture').mkdir();(self.root/'fixture/test.rc').write_bytes(SOURCE);(self.root/'src/vm').mkdir(parents=True);(self.root/'src/vm/vm.h').write_bytes(b'');(self.root/'vc++2017').mkdir();(self.root/'tool.py').write_bytes(b'fixture producer')
        self.frozen=FrozenInputs(self.root)
        for p in ('fixture/test.rc','src/vm/vm.h','tool.py'):self.frozen.read(p)
        self.frozen.producer_hashes={'tool.py':self.frozen.hashes['tool.py']};self.frozen.tracked=b'fixture/test.rc\0';self.frozen.source_commit='fixturecommit'
        self.patches=[patch.object(inventory,'ROOT',self.root),patch.object(inventory,'capture_inputs',return_value=self.frozen),patch.object(inventory,'producer',return_value=self.frozen.producer_hashes),patch.object(inventory.subprocess,'check_output',side_effect=lambda args,**kw:self.frozen.tracked if args[1]=='ls-files' else b'fixturecommit\n')]
        for p in self.patches:p.start()
    def tearDown(self):
        for p in self.patches[::-1]:p.stop()
        self.tmp.cleanup()
    def assemble(self,frozen,corrupt=False):
        from tools.neocscp.menu.parser import parse_rc
        d=parse_rc(b'fixture/test.rc',frozen.read('fixture/test.rc'),'fixture-blob')
        if corrupt:d['nodes'][1]['command_key']='ID_BAD'
        outputs={'rc-ir.json':canonical([d]),'android-raw.json':canonical([]),'machine-bindings.json':canonical([]),'summary.json':canonical({'fixture':True})}
        outputs['manifest.json']=canonical({'outputs':{p:sha(raw) for p,raw in outputs.items()},'captured_input_digests':dict(frozen.hashes)})
        return outputs
    def initial(self):
        with patch.object(inventory,'assemble',side_effect=self.assemble):inventory.run(self.target)
        return regular_tree(self.target)
    def test_parse_failure_preserves_previous_bundle(self):
        old=self.initial()
        with patch.object(inventory,'assemble',side_effect=Refusal('PARSE_FAILURE','fixture')),self.assertRaisesRegex(Refusal,'PARSE_FAILURE'):inventory.run(self.target,old)
        self.assertEqual(regular_tree(self.target),old)
    def test_independent_validation_failure_preserves_previous_bundle(self):
        old=self.initial()
        with patch.object(inventory,'assemble',side_effect=lambda f:self.assemble(f,True)),self.assertRaisesRegex(Refusal,'INDEPENDENT_MISMATCH'):inventory.run(self.target,old)
        self.assertEqual(regular_tree(self.target),old)
    def test_write_failure_preserves_previous_bundle(self):
        old=self.initial()
        with patch.object(inventory,'assemble',side_effect=self.assemble),patch('tools.neocscp.menu.transaction.os.fsync',side_effect=OSError('fixture write failure')),self.assertRaises(OSError):inventory.run(self.target,old)
        self.assertEqual(regular_tree(self.target),old)
        self.assertFalse(list(self.root.glob('.bundle.menu-stage-*')));self.assertFalse((self.root/'.bundle.menu-lock').exists())
    def test_stale_first_read_input_preserves_previous_bundle(self):
        old=self.initial()
        with patch.object(inventory,'assemble',side_effect=self.assemble),self.assertRaisesRegex(Refusal,'STALE_INPUT'):
            inventory.run(self.target,old,before_publish=lambda:(self.root/'fixture/test.rc').write_bytes(SOURCE+b'changed'))
        self.assertEqual(regular_tree(self.target),old)
    def test_immutable_new_bundle_and_explicit_expected_update(self):
        old=self.initial()
        with patch.object(inventory,'assemble',side_effect=self.assemble):
            with self.assertRaisesRegex(Refusal,'STALE_TARGET'):inventory.run(self.target)
            inventory.run(self.target,old)
            inventory.run(self.root/'second')
        self.assertEqual(regular_tree(self.target),old);self.assertEqual(regular_tree(self.root/'second'),old)
