"""Proposal fixtures; never a boss-approved menu or SDK/profile."""
import copy,unittest
from tools.neocscp.canonical import Refusal,b64
from tools.neocscp.menu.android_draft import constructor
from tools.neocscp.menu.handler_draft import extract
from tools.neocscp.menu.draft import Symbols,query_effect
from tools.neocscp.menu.draft_oracle import verify_constructor,verify_handler,verify_features
from tools.neocscp.menu.cpp_facts import View

ANDROID=b'''Menu::Menu() {
 int rootId = addNode(0, "Root", Category, -1);
 int subId = addNode(rootId, "Child", Category, -1);
 for (int i = 0; i < 2; i++) {
  addNode(subId, "A " + std::to_string(i), Property, ID_A0 + i);
  addNode(subId, "B " + std::to_string(i), Property, ID_B0 + i);
 }
}
'''
HANDLER=b'''/* case ID_FAKE: config.trap = 1;
#if FAKE
*/
#define MENU_ITEMS(drv, ID_OPEN) \\
 case ID_OPEN: if(emu) { open_dialog(drv); } break;
void update(Menu *h, int ID_ITEM) {
 h->EnableMenuItem(ID_ITEM, emu && emu->inserted());
}
void dispatch(int wParam) {
 switch(wParam) {
 case ID_A0: case ID_A1:
  config.power = wParam - ID_A0;
  if(emu) { emu->update_config(); }
  break;
 MENU_ITEMS(2, ID_OPEN2)
 default: break;
 }
 update(menu, ID_A0);
}
'''
def android():
 d=constructor(b'fixture/a.cpp',ANDROID,'fixture')
 for n in d['instances']:n['category']='common'
 return d

class DraftHierarchy(unittest.TestCase):
 def test_source_order_parent_and_literal_loop(self):
  d=android();self.assertEqual(verify_constructor(d,ANDROID),(4,6));self.assertEqual([n['label'] for n in d['instances'][-4:]],['A 0','B 0','A 1','B 1'])
 def test_parent_mutation_rejected(self):
  d=android();d['templates'][2]['parent_id']=d['templates'][0]['id']
  with self.assertRaises(Refusal):verify_constructor(d,ANDROID)
 def test_same_count_label_substitution_rejected(self):
  d=android();d['instances'][3]['label']='same-count-wrong'
  with self.assertRaises(Refusal):verify_constructor(d,ANDROID)
 def test_loop_iteration_order_rejected(self):
  d=android();d['instances'][2],d['instances'][3]=d['instances'][3],d['instances'][2]
  with self.assertRaises(Refusal):verify_constructor(d,ANDROID)
 def test_guard_not_false_or_dropped(self):
  raw=ANDROID.replace(b' int subId',b'#ifdef UNKNOWN\n int subId').replace(b' for (int',b'#endif\n for (int')
  d=constructor(b'fixture/a.cpp',raw,'fixture');self.assertTrue(d['templates'][1]['condition_ids'])
 def test_unproven_loop_retains_expression(self):
  raw=ANDROID.replace(b'i < 2',b'i < LIMIT');d=constructor(b'fixture/a.cpp',raw,'fixture');self.assertIsNone(d['loops'][0]['proof']);self.assertEqual(d['instances'][2]['command_expression'],'ID_A0 + i')

class DraftHandlers(unittest.TestCase):
 def test_actual_case_macro_and_query_binding(self):
  h=extract(b'fixture/win32/winmain.cpp',HANDLER,'fixture');self.assertEqual(verify_handler(h,HANDLER),3);self.assertEqual(len(h['macro_expansions']),1);q=h['query_operations'][0];self.assertEqual(q['arguments'][0],'ID_A0');self.assertEqual(q['bindings']['ID_ITEM'],'ID_A0')
 def test_comment_and_string_do_not_create_handlers(self):
  raw=HANDLER.replace(b' config.power',b' log("case ID_STRING: trap()");\n config.power');h=extract(b'fixture/win32/winmain.cpp',raw,'fixture');self.assertEqual(verify_handler(h,raw),3)
 def test_case_same_count_substitution_rejected(self):
  h=extract(b'fixture/win32/winmain.cpp',HANDLER,'fixture');h['invoke_groups'][0]['labels'][0]['expression']='ID_WRONG'
  with self.assertRaises(Refusal):verify_handler(h,HANDLER)
 def test_macro_bound_argument_substitution_rejected(self):
  h=extract(b'fixture/win32/winmain.cpp',HANDLER,'fixture');h['macro_expansions'][0]['bindings']['drv']='3'
  with self.assertRaises(Refusal):verify_handler(h,HANDLER)
 def test_query_param_and_binding_mutation_rejected(self):
  h=extract(b'fixture/win32/winmain.cpp',HANDLER,'fixture');q=h['query_operations'][0];q['bindings']['ID_ITEM']='ID_WRONG';q['arguments'][0]='ID_WRONG'
  with self.assertRaises(Refusal):verify_handler(h,HANDLER)
 def test_body_operation_config_mutation_rejected(self):
  h=extract(b'fixture/win32/winmain.cpp',HANDLER,'fixture');h['invoke_groups'][0]['features']['config_references'][0]['field']='wrong'
  with self.assertRaises(Refusal):verify_handler(h,HANDLER)
 def test_query_coverage_not_only_count(self):
  h=extract(b'fixture/win32/winmain.cpp',HANDLER,'fixture');h['query_operations']=[]
  with self.assertRaises(Refusal):verify_handler(h,HANDLER)
 def test_aliases_are_distinct_occurrences(self):
  h=extract(b'fixture/win32/winmain.cpp',HANDLER,'fixture');self.assertEqual([l['expression'] for l in h['invoke_groups'][0]['labels']],['ID_A0','ID_A1'])

class SymbolRelations(unittest.TestCase):
 def test_series_requires_source_arithmetic_not_integer_merge(self):
  labels={'labels':[{'symbol':n,'definitions':[{'id':n,'integer_decimal':str(value)}]} for n,value in [('ID_A0',100),('ID_A1',101),('ID_ALIAS',101),('ID_A2',120)]]};s=Symbols(labels);self.assertEqual(s.canonical('ID_A0 + 1'),'ID_A1');self.assertEqual(s.canonical('ID_ALIAS'),'ID_ALIAS');self.assertEqual(s.canonical('ID_A0+2'),'ID_A0+2')
 def test_radio_bounds_remain_source_expressions(self):
  q={'callee':'CheckMenuRadioItem','operation':'CheckMenuRadioItem','arguments':['menu','ID_FILTER_RGB','ID_FILTER_NONE','ID_FILTER_RF','MF_BYCOMMAND']};e=query_effect(q);self.assertEqual(e['target_last'],'ID_FILTER_NONE');self.assertIn('legacy',e['checked_semantics'])

class QueryObjectSemantics(unittest.TestCase):
 def test_win_menuiteminfo_uses_object_not_position_boolean(self):
  q={'callee':'SetMenuItemInfo','operation':'SetMenuItemInfo','arguments':['menu','ID_A0','FALSE','&info']};e=query_effect(q);self.assertEqual(e['state_expression'],'&info');self.assertEqual(e['by_position_expression'],'FALSE')

class ActualBaseMenuFixture(unittest.TestCase):
 def test_real_base_menu_caption_initial_state_and_loop_order(self):
  import tempfile,pathlib,subprocess
  header=(pathlib.Path(__file__).resolve().parents[4]/'src/Android/menu/BaseMenu.h')
  with tempfile.TemporaryDirectory() as td:
   root=pathlib.Path(td);source=root/'consumer.cpp';source.write_text('#include "'+str(header)+'"\n#include <cassert>\nint main(){BaseMenu menu;int root=menu.addNode(0,"Root",Category,-1);for(int i=0;i<2;i++){menu.addNode(root,"A,; "+std::to_string(i),Property,100+i);menu.addNode(root,"B "+std::to_string(i),Property,200+i);}auto nodes=menu.getNodes(root);assert(nodes.size()==4);assert(nodes[0].caption=="A   0");assert(nodes[1].caption=="B 0");assert(nodes[2].caption=="A   1");assert(!nodes[0].checked&&nodes[0].enabled);menu.EnableMenuItem(100,false);assert(!menu.getNode(nodes[0].nodeId).enabled);}')
   r=subprocess.run(['/usr/bin/clang++','-std=c++17',str(source),'-o',str(root/'consumer')],capture_output=True);self.assertEqual(r.returncode,0,r.stderr.decode());subprocess.run([str(root/'consumer')],check=True)

class SemanticOracleTraps(unittest.TestCase):
 def dataset(self):
  from tools.neocscp.menu.draft import command_ledger,classify_nodes
  labels={'labels':[{'symbol':name,'definitions':[{'id':name,'integer_decimal':str(value)}]} for name,value in [('ID_A0',100),('ID_A1',101),('ID_B0',200),('ID_B1',201)]]}
  symbols=Symbols(labels);a=constructor(b'fixture/a.cpp',ANDROID,'fixture');handlers=[extract(p,HANDLER,'fixture') for p in (b'fixture/win32/winmain.cpp',b'fixture/Android/android_main.cpp')];ledger=command_ledger([a],[],handlers,symbols);classify_nodes([a],ledger,symbols);return {'android_constructors':[a],'handler_units':handlers,'commands':ledger},labels
 def test_classification_not_label_or_frequency(self):
  from tools.neocscp.menu.draft_oracle import verify_semantic_links
  d,_=self.dataset();verify_semantic_links(d);c=next(c for c in d['commands'] if c['command_key']=='ID_A0');c['category']='machine-specific'
  with self.assertRaises(Refusal):verify_semantic_links(d)
 def test_query_same_count_wrong_command_rejected(self):
  from tools.neocscp.menu.draft_oracle import verify_command_correspondence
  d,labels=self.dataset();verify_command_correspondence(d,labels,[]);a=next(c for c in d['commands'] if c['command_key']=='ID_A0');b=next(c for c in d['commands'] if c['command_key']=='ID_B0');b['query_refs']=a['query_refs'];a['query_refs']=[]
  with self.assertRaises(Refusal):verify_command_correspondence(d,labels,[])
 def test_invoke_alias_swap_rejected(self):
  from tools.neocscp.menu.draft_oracle import verify_command_correspondence
  d,labels=self.dataset();a=next(c for c in d['commands'] if c['command_key']=='ID_A0');b=next(c for c in d['commands'] if c['command_key']=='ID_A1');a['invoke_refs'],b['invoke_refs']=b['invoke_refs'],a['invoke_refs']
  with self.assertRaises(Refusal):verify_command_correspondence(d,labels,[])

class ShiftedLabelLoop(unittest.TestCase):
 def test_observed_dipswitch_label_i_plus_one(self):
  raw=ANDROID.replace(b'std::to_string(i)',b'std::to_string(i + 1)');d=constructor(b'fixture/a.cpp',raw,'fixture')
  for n in d['instances']:n['category']='common'
  self.assertEqual(verify_constructor(d,raw),(4,6));self.assertEqual([n['label'] for n in d['instances'][-4:]],['A 1','B 1','A 2','B 2'])

class ConservativeLoopProof(unittest.TestCase):
 def test_transfers_alias_and_unknown_calls_remain_symbolic(self):
  for statement in (b'if(i==1){break;}',b'continue;',b'return;',b'goto done;',b'throw error;',b'int *p=&i;',b'unknown(i);',b'i *= 2;'):
   raw=ANDROID.replace(b'  addNode(subId, "A ',b'  '+statement+b'\n  addNode(subId, "A ')
   d=constructor(b'fixture/a.cpp',raw,'fixture');self.assertIsNone(d['loops'][0]['proof'],statement);self.assertTrue(d['loops'][0]['unresolved_reason']);self.assertEqual(d['instances'][2]['command_expression'],'ID_A0 + i')
 def test_nested_loop_parent_execution_and_independent_order(self):
  raw=b'''Menu::Menu(){
 int rootId = addNode(0,"Root",Category,-1);
 for(int i=0;i<2;i++){
 int p = addNode(rootId,"P",Category,-1);
 for(int j=0;j<2;j++){
 addNode(p,"A",Property,ID_A0+j);
 addNode(p,"B",Property,ID_B0+j);
 }
 }
}'''
  d=constructor(b'fixture/a.cpp',raw,'fixture')
  for n in d['instances']:n['category']='common'
  self.assertEqual(verify_constructor(d,raw),(4,11));self.assertEqual([n['ordinal'] for n in d['instances'][2:6]],[0,1,2,3]);self.assertNotEqual(d['instances'][2]['parent_id'],d['instances'][7]['parent_id'])

class InvokeFlowLimits(unittest.TestCase):
 def test_linear_fallthrough_preserves_both_actions(self):
  h=extract(b'fixture/win32/a.cpp',b'void f(int wParam){switch(wParam){case ID_A:foo();case ID_B:bar();break;}}','fixture');a,b=h['invoke_groups'];self.assertEqual(a['flow']['status'],'linear-fallthrough');self.assertEqual(a['invoke_chain']['group_ids'],[a['id'],b['id']]);self.assertIsNone(a['invoke_chain']['unresolved_reason'])
 def test_conditional_break_not_certified(self):
  h=extract(b'fixture/win32/a.cpp',b'void f(int wParam){switch(wParam){case ID_A:if(x)break;foo();case ID_B:bar();break;}}','fixture');self.assertTrue(h['invoke_groups'][0]['invoke_chain']['unresolved_reason'])
 def test_android_only_config_is_not_common_without_ruling(self):
  from tools.neocscp.menu.draft import command_ledger
  a=constructor(b'fixture/a.cpp',ANDROID,'fixture');h=extract(b'fixture/Android/a.cpp',HANDLER,'fixture');s=Symbols({'labels':[]});c=next(x for x in command_ledger([a],[],[h],s) if x['command_key']=='ID_A0');self.assertEqual(c['category'],'unclassified')
