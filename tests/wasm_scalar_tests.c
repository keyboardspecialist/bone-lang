#include "support/native_progress.h"
#define main sol_scalar_suite
#include "wasm_scalar_internal.h"
#include "support/scalar_progress.h"
#include "sol/package.h"
#include "sol/interpreter.h"
#include "sol/mir_eval.h"
#include "validated_ir_internal.h"
#include "wasm_represented.h"
#include "mir_runtime_conventions_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasm.h>

bool sol_mir_linkage_test_sha256(const void *bytes, size_t length,
    SolMirLinkageDigest *digest);

static int failures;
#define CHECK(value) do { if (!(value)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #value); \
    ++failures; \
} } while (0)
static bool output_zero(const SolWasmScalarOutput *output);
static bool usage_equal(const SolWasmScalarUsage *left, const SolWasmScalarUsage *right);

typedef struct { SolDiagnostics d; SolHirModule h; SolTypeTable t; SolEffectTable e; SolContractTable k; SolIr ir; SolPackage p; } Fixture;
typedef struct { SolMirConcreteProgram c; SolMirRuntimeConventions n; SolMirRuntimeValues v; SolMirRuntimeCleanup q; SolMirRuntimeHostAbi a; SolMirRuntimeHandlerAbi h; SolMirRuntimeLoweredProgram l; } Pipeline;

static void fixture_init(Fixture*x){memset(x,0,sizeof*x);sol_diagnostics_init(&x->d);sol_hir_module_init(&x->h);sol_type_table_init(&x->t);sol_effect_table_init(&x->e);sol_contract_table_init(&x->k);sol_ir_init(&x->ir);sol_package_init(&x->p);}
static void fixture_free(Fixture*x){sol_package_free(&x->p);sol_ir_free(&x->ir);sol_contract_table_free(&x->k);sol_effect_table_free(&x->e);sol_type_table_free(&x->t);sol_hir_module_free(&x->h);sol_diagnostics_free(&x->d);}
static SolIrCallableId named(const SolIr*x,const char*n){for(size_t i=0;i<x->callable_count;i++)if(x->callables[i].kind==SOL_IR_CALLABLE_FUNCTION&&!strcmp(x->callables[i].name,n))return i;return SOL_IR_NONE;}
static bool fixture_load(Fixture*x,const char*directory){char error[256];if(!sol_package_load_directory(&x->p,directory,&x->d,error,sizeof error)||x->p.file_count>2)return false;SolHirFileScope s[2];for(size_t i=0;i<x->p.file_count;i++)s[i]=(SolHirFileScope){x->p.files[i].module_name,x->p.files[i].import_start,x->p.files[i].import_count,x->p.files[i].item_start,x->p.files[i].item_count};return sol_hir_lower_scoped(&x->p.source,&x->p.syntax,s,x->p.file_count,&x->h,&x->d)&&sol_type_check(&x->p.source,&x->p.syntax,&x->h,&x->t,&x->d)&&sol_effect_check(&x->p.source,&x->p.syntax,&x->h,&x->t,&x->e,&x->d)&&sol_contract_lower(&x->p.source,&x->p.syntax,&x->h,&x->t,&x->e,&x->k,&x->d)&&sol_ir_lower_scoped(&x->p.source,&x->p.syntax,&x->h,&x->t,&x->e,&x->k,x->p.files,x->p.file_count,&x->ir,&x->d);}
static void pipeline_init(Pipeline*x){memset(x,0,sizeof*x);sol_mir_concrete_program_init(&x->c);sol_mir_runtime_conventions_init(&x->n);sol_mir_runtime_values_init(&x->v);sol_mir_runtime_cleanup_init(&x->q);sol_mir_runtime_host_abi_init(&x->a);sol_mir_runtime_handler_abi_init(&x->h);sol_mir_runtime_lowered_program_init(&x->l);}
static void pipeline_free(Pipeline*x){sol_mir_runtime_lowered_program_free(&x->l);sol_mir_runtime_handler_abi_free(&x->h);sol_mir_runtime_host_abi_free(&x->a);sol_mir_runtime_cleanup_free(&x->q);sol_mir_runtime_values_free(&x->v);sol_mir_runtime_conventions_free(&x->n);sol_mir_concrete_program_free(&x->c);}
static bool pipeline_build_ir(const SolIr*ir,SolDiagnostics*d,Pipeline*x,SolIrCallableId callable,SolMirProgramRootKind kind){SolMirProgramRoot r={callable,kind};SolMirTargetDescriptor t=sol_mir_target_wasm32();return r.callable!=SOL_IR_NONE&&sol_mir_concrete_program_build(&(SolMirConcreteBuildRequest){ir,&r,1,NULL,0,&t,NULL},&x->c,d)==SOL_MIR_CONCRETE_BUILD_SUCCEEDED&&sol_mir_runtime_conventions_build(&(SolMirRuntimeConventionsBuildRequest){&x->c,NULL},&x->n,d)==SOL_MIR_RUNTIME_CONVENTIONS_BUILD_SUCCEEDED&&sol_mir_runtime_values_build(&(SolMirRuntimeValuesBuildRequest){&x->n,NULL},&x->v,d)==SOL_MIR_RUNTIME_VALUES_BUILD_SUCCEEDED&&sol_mir_runtime_cleanup_build(&(SolMirRuntimeCleanupBuildRequest){&x->n,&x->v,NULL},&x->q,d)==SOL_MIR_RUNTIME_CLEANUP_BUILD_SUCCEEDED&&sol_mir_runtime_host_abi_build(&(SolMirRuntimeHostAbiBuildRequest){&x->n,&x->v,&x->q,NULL},&x->a,d)==SOL_MIR_RUNTIME_HOST_ABI_BUILD_SUCCEEDED&&sol_mir_runtime_handler_abi_build(&(SolMirRuntimeHandlerAbiBuildRequest){&x->n,&x->v,&x->q,&x->a,NULL},&x->h,d)==SOL_MIR_RUNTIME_HANDLER_ABI_BUILD_SUCCEEDED&&sol_mir_runtime_lowered_program_build(&(SolMirRuntimeLoweredProgramBuildRequest){&x->n,&x->v,&x->q,&x->a,&x->h,NULL},&x->l,d)==SOL_MIR_RUNTIME_LOWERED_PROGRAM_BUILD_SUCCEEDED;}
static bool pipeline_build(Fixture*f,Pipeline*x,const char*root,SolMirProgramRootKind kind){return pipeline_build_ir(&f->ir,&f->d,x,named(&f->ir,root),kind);}

static bool name_equal(const wasm_name_t*n,const char*s){return n&&n->size==strlen(s)&&!memcmp(n->data,s,n->size);}
static bool export_shape(const SolWasmBackendBytes*b,const char*entry){wasm_engine_t*e=wasm_engine_new();wasm_store_t*s=e?wasm_store_new(e):NULL;wasm_byte_vec_t bytes={b->count,(wasm_byte_t*)b->bytes};wasm_module_t*m=s?wasm_module_new(s,&bytes):NULL;wasm_exporttype_vec_t x;bool ok=m!=NULL;if(ok){wasm_module_exports(m,&x);ok=x.size==(entry?3:2);bool code=false,site=false,call=false;for(size_t i=0;i<x.size;i++){const wasm_name_t*n=wasm_exporttype_name(x.data[i]);wasm_externkind_t k=wasm_externtype_kind(wasm_exporttype_type(x.data[i]));code|=k==WASM_EXTERN_GLOBAL&&name_equal(n,SOL_WASM_SCALAR_FAILURE_CODE_EXPORT);site|=k==WASM_EXTERN_GLOBAL&&name_equal(n,SOL_WASM_SCALAR_FAILURE_SITE_EXPORT);call|=entry&&k==WASM_EXTERN_FUNC&&name_equal(n,entry);}ok=ok&&code&&site&&(entry?call:true);wasm_exporttype_vec_delete(&x);}if(m)wasm_module_delete(m);if(s)wasm_store_delete(s);if(e)wasm_engine_delete(e);return ok;}
static bool scalar_value(const Pipeline *pipeline, SolMirMaterializedValueId value) {
    const SolMirMaterialization *m = &pipeline->c.materialization;
    if (value >= m->value_count || m->values[value].type >= pipeline->c.layout.type_count)
        return false;
    SolMirRecipeId recipe = pipeline->c.layout.types[m->values[value].type].recipe;
    return recipe < pipeline->c.layout.representation->recipe_count
        && (pipeline->c.layout.representation->recipes[recipe].kind == SOL_MIR_RECIPE_INT64
            || pipeline->c.layout.representation->recipes[recipe].kind == SOL_MIR_RECIPE_BOOL);
}
static bool terminator_uses_edge(const SolMirMaterializedTerminator *term, size_t edge) {
    return ((term->kind == SOL_MIR_TERM_GOTO || term->kind == SOL_MIR_TERM_BREAK
        || term->kind == SOL_MIR_TERM_CONTINUE) && term->edge == edge)
        || (term->kind == SOL_MIR_TERM_BRANCH
            && (term->true_edge == edge || term->false_edge == edge));
}
static bool entry_true_edge_reaches(const SolMirMaterialization *m,
    const SolMirMaterializedImage *image, SolMirMaterializedBlockId block) {
    if (image->entry >= m->block_count) return false;
    const SolMirMaterializedTerminator *term = &m->blocks[image->entry].terminator;
    if (term->kind != SOL_MIR_TERM_BRANCH || term->condition >= m->value_count
        || term->true_edge >= m->edge_count) return false;
    const SolMirMaterializedValue *condition = &m->values[term->condition];
    if (condition->instruction >= m->instruction_count) return false;
    const SolMirMaterializedInstruction *definition = &m->instructions[condition->instruction];
    return definition->kind == SOL_MIR_INST_CONST_BOOL && definition->boolean
        && m->edges[term->true_edge].block == block;
}
static bool entry_uses_one_argument_scalar_return_edge(const Pipeline *pipeline,
    SolMirLinkageCallableId callable) {
    const SolMirConcreteProgram *concrete = &pipeline->c;
    const SolMirMaterialization *m = &concrete->materialization;
    if (callable >= concrete->linkage.callable_count) return false;
    SolMirPlanInstanceId image_id = concrete->linkage.callables[callable].instance;
    if (image_id >= m->image_count) return false;
    const SolMirMaterializedImage *image = &m->images[image_id];
    for (size_t edge = 0; edge < m->edge_count; ++edge) {
        const SolMirMaterializedEdge *item = &m->edges[edge];
        const SolMirRuntimeLoweredImageEdge *owner = &pipeline->l.image_edges[edge];
        if (owner->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || owner->edge != edge
            || owner->image != image_id || owner->target != item->block
            || owner->source < image->blocks.offset
            || owner->source - image->blocks.offset >= image->blocks.count
            || item->block < image->blocks.offset
            || item->block - image->blocks.offset >= image->blocks.count
            || item->block >= m->block_count || item->arguments.count != 1
            || item->arguments.offset >= m->edge_value_count) continue;
        const SolMirMaterializedBlock *target = &m->blocks[item->block];
        if (target->parameters.count != 1 || target->parameters.offset >= m->parameter_value_count)
            continue;
        SolMirMaterializedValueId argument = m->edge_values[item->arguments.offset];
        SolMirMaterializedValueId parameter = m->parameter_values[target->parameters.offset];
        if (argument >= m->value_count || parameter >= m->value_count
            || m->values[argument].type != m->values[parameter].type
            || !scalar_value(pipeline, argument)
            || !entry_true_edge_reaches(m, image, owner->source)
            || !terminator_uses_edge(&m->blocks[owner->source].terminator, edge)
            || target->terminator.kind != SOL_MIR_TERM_RETURN) continue;
        SolMirMaterializedLocalId stored_local = SOL_MIR_MATERIALIZED_NONE;
        bool return_loads_stored_parameter = false;
        for (size_t i = 0; i < target->instructions.count; ++i) {
            const SolMirMaterializedInstruction *instruction = &m->instructions[
                target->instructions.offset + i];
            if (instruction->kind == SOL_MIR_INST_STORE && instruction->left == parameter
                && instruction->place < m->place_count
                && m->places[instruction->place].local < m->local_count)
                stored_local = m->places[instruction->place].local;
            if (instruction->kind == SOL_MIR_INST_LOAD_COPY
                && instruction->result == target->terminator.value
                && instruction->place < m->place_count
                && stored_local != SOL_MIR_MATERIALIZED_NONE
                && m->places[instruction->place].local == stored_local)
                return_loads_stored_parameter = true;
        }
        if (!return_loads_stored_parameter) continue;
        return true;
    }
    return false;
}
typedef struct { uint8_t tag,kind; const uint8_t *path,*symbol;uint32_t path_length,start,end,symbol_length,ordinal; } Provenance;
static bool uleb(const uint8_t*b,size_t n,size_t*at,uint32_t*out){uint32_t value=0;unsigned shift=0;while(*at<n&&shift<35){uint8_t x=b[(*at)++];if((x&0x7f)>UINT32_MAX>>shift)return false;value|=(uint32_t)(x&0x7f)<<shift;if(!(x&0x80)){*out=value;return true;}shift+=7;}return false;}
static int provenance_cmp(const Provenance*a,const Provenance*b){if(a->tag!=b->tag)return a->tag<b->tag?-1:1;size_t n=a->path_length<b->path_length?a->path_length:b->path_length;int q=memcmp(a->path,b->path,n);if(q)return q;if(a->path_length!=b->path_length)return a->path_length<b->path_length?-1:1;if(a->start!=b->start)return a->start<b->start?-1:1;if(a->end!=b->end)return a->end<b->end?-1:1;n=a->symbol_length<b->symbol_length?a->symbol_length:b->symbol_length;q=memcmp(a->symbol,b->symbol,n);if(q)return q;if(a->symbol_length!=b->symbol_length)return a->symbol_length<b->symbol_length?-1:1;if(a->ordinal!=b->ordinal)return a->ordinal<b->ordinal?-1:1;return (int)a->kind-(int)b->kind;}
static bool u32le(const uint8_t*b,size_t n,size_t*at,uint32_t*out){if(*at>n||n-*at<4)return false;*out=(uint32_t)b[*at]|(uint32_t)b[*at+1]<<8|(uint32_t)b[*at+2]<<16|(uint32_t)b[*at+3]<<24;*at+=4;return true;}
static bool path_clean(const uint8_t*p,size_t n){if(n==0||p[0]=='/')return false;for(size_t i=1;i<n;i++)if(p[i-1]=='.'&&p[i]=='.')return false;return true;}
static bool provenance_decode(const SolWasmBackendBytes*b,Provenance*out,size_t cap,size_t*count){size_t at=8,found=0;*count=0;if(b->count<8||memcmp(b->bytes,"\0asm\1\0\0\0",8))return false;while(at<b->count){uint32_t length;if(at>=b->count)return false;uint8_t id=b->bytes[at++];if(!uleb(b->bytes,b->count,&at,&length)||length>b->count-at)return false;size_t end=at+length;if(id!=0){at=end;continue;}uint32_t name;if(!uleb(b->bytes,end,&at,&name)||name>end-at||name!=strlen(SOL_WASM_SCALAR_PROVENANCE_SECTION)||memcmp(b->bytes+at,SOL_WASM_SCALAR_PROVENANCE_SECTION,name)){at=end;continue;}at+=name;if(++found!=1||end-at<12||memcmp(b->bytes+at,"P42P",4))return false;at+=4;uint32_t version,records;if(!u32le(b->bytes,end,&at,&version)||!u32le(b->bytes,end,&at,&records)||version!=1||records>cap)return false;for(uint32_t i=0;i<records;i++){Provenance*r=&out[i];if(end-at<4)return false;r->tag=b->bytes[at++];r->kind=b->bytes[at++];if(b->bytes[at++]||b->bytes[at++])return false;if(!u32le(b->bytes,end,&at,&r->path_length)||r->path_length>end-at)return false;r->path=b->bytes+at;at+=r->path_length;if(!u32le(b->bytes,end,&at,&r->start)||!u32le(b->bytes,end,&at,&r->end)||!u32le(b->bytes,end,&at,&r->symbol_length)||r->symbol_length>end-at)return false;r->symbol=b->bytes+at;at+=r->symbol_length;if(!u32le(b->bytes,end,&at,&r->ordinal)||!path_clean(r->path,r->path_length))return false;if(i&&provenance_cmp(&out[i-1],r)>=0)return false;}if(at!=end)return false;*count=records;}return found==1;}
static bool invoke_named_observed(const SolWasmBackendBytes *b, const char *entry,
    int32_t code, int32_t site, int64_t *observed) {
    wasm_engine_t *e = wasm_engine_new();
    wasm_store_t *s = e ? wasm_store_new(e) : NULL;
    wasm_byte_vec_t bytes = {b->count, (wasm_byte_t *)b->bytes};
    wasm_module_t *m = s ? wasm_module_new(s, &bytes) : NULL;
    wasm_exporttype_vec_t types;
    wasm_importtype_vec_t imports;
    wasm_extern_vec_t exports = WASM_EMPTY_VEC, none = WASM_EMPTY_VEC;
    wasm_trap_t *t = NULL;
    wasm_instance_t *i = NULL;
    size_t fi = SIZE_MAX, ci = SIZE_MAX, si = SIZE_MAX;
    bool ok = m != NULL;
    if (ok) {
        wasm_module_imports(m, &imports);
        ok = imports.size == 0;
        wasm_importtype_vec_delete(&imports);
        wasm_module_exports(m, &types);
        for (size_t q = 0; q < types.size; ++q) {
            const wasm_name_t *n = wasm_exporttype_name(types.data[q]);
            wasm_externkind_t k = wasm_externtype_kind(wasm_exporttype_type(types.data[q]));
            if (name_equal(n, entry)) {
                if (k != WASM_EXTERN_FUNC || fi != SIZE_MAX) ok = false;
                fi = q;
            }
            if (name_equal(n, SOL_WASM_SCALAR_FAILURE_CODE_EXPORT)) {
                if (k != WASM_EXTERN_GLOBAL || ci != SIZE_MAX) ok = false;
                ci = q;
            }
            if (name_equal(n, SOL_WASM_SCALAR_FAILURE_SITE_EXPORT)) {
                if (k != WASM_EXTERN_GLOBAL || si != SIZE_MAX) ok = false;
                si = q;
            }
        }
        ok = ok && fi != SIZE_MAX && ci != SIZE_MAX && si != SIZE_MAX;
        wasm_exporttype_vec_delete(&types);
    }
    if (ok) i = wasm_instance_new(s, m, &none, &t);
    if (t) { wasm_trap_delete(t); t = NULL; ok = false; }
    if (ok && !i) ok = false;
    if (ok) {
        wasm_instance_exports(i, &exports);
        ok = fi < exports.size && ci < exports.size && si < exports.size;
        if (ok) {
            wasm_func_t *f = wasm_extern_as_func(exports.data[fi]);
            wasm_global_t *c = wasm_extern_as_global(exports.data[ci]);
            wasm_global_t *z = wasm_extern_as_global(exports.data[si]);
            wasm_functype_t *ft = f ? wasm_func_type(f) : NULL;
            const wasm_valtype_vec_t *ps = ft ? wasm_functype_params(ft) : NULL;
            const wasm_valtype_vec_t *rs = ft ? wasm_functype_results(ft) : NULL;
            wasm_val_t out[1], x, y;
            wasm_val_vec_t a = WASM_EMPTY_VEC, r = WASM_ARRAY_VEC(out);
            ok = f && c && z && ps && rs && ps->size == 0 && rs->size == 1
                && wasm_valtype_kind(rs->data[0]) == WASM_I64;
            if (ok) t = wasm_func_call(f, &a, &r);
            if (t) { wasm_trap_delete(t); t = NULL; ok = false; }
            if (ok) {
                wasm_global_get(c, &x);
                wasm_global_get(z, &y);
                ok = out[0].kind == WASM_I64 && x.kind == WASM_I32
                    && y.kind == WASM_I32 && x.of.i32 == code && y.of.i32 == site;
                if (ok) *observed = out[0].of.i64;
            }
            if (ft) wasm_functype_delete(ft);
        }
    }
    wasm_extern_vec_delete(&exports);
    if (i) wasm_instance_delete(i);
    if (m) wasm_module_delete(m);
    if (s) wasm_store_delete(s);
    if (e) wasm_engine_delete(e);
    return ok;
}
static bool invoke_named(const SolWasmBackendBytes *b, const char *entry,
    int64_t value, int32_t code, int32_t site) {
    int64_t observed;
    return invoke_named_observed(b, entry, code, site, &observed) && observed == value;
}

static bool failure_for(const Pipeline*,SolMirOperationOpcode,bool,size_t*,size_t*);
static bool failure_record(const Pipeline*,const Provenance*,size_t,size_t,size_t*);
static void test_fixture(const char*leaf,const char*root,SolMirProgramRootKind kind,int64_t expected){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/%s",SOL_TEST_SOURCE_DIR,leaf);Fixture f;Pipeline p;fixture_init(&f);pipeline_init(&p);CHECK(fixture_load(&f,directory));CHECK(pipeline_build(&f,&p,root,kind));if(p.l.authentication){SolWasmScalarBuildRequest r={&p.l,directory,NULL};SolWasmScalarOutput a,b;sol_wasm_scalar_output_init(&a);sol_wasm_scalar_output_init(&b);CHECK(sol_wasm_scalar_build_scalar(&r,&a,&f.d)==SOL_WASM_SCALAR_OK);CHECK(sol_wasm_scalar_build_scalar(&r,&b,&f.d)==SOL_WASM_SCALAR_OK);CHECK(a.bytes.count==b.bytes.count&&!memcmp(a.bytes.bytes,b.bytes.bytes,a.bytes.count));CHECK(sol_wasm_scalar_validate_scalar(&a.bytes)==SOL_WASM_SCALAR_OK);if(kind==SOL_MIR_PROGRAM_ROOT_ENTRY){CHECK(p.n.entry_count==1);if(p.n.entry_count==1){if(!strcmp(leaf,"p42_scalar"))CHECK(entry_uses_one_argument_scalar_return_edge(&p,p.n.entries[0].callable));CHECK(export_shape(&a.bytes,p.n.entries[0].symbol.bytes));CHECK(invoke_named(&a.bytes,p.n.entries[0].symbol.bytes,expected,0,0));}}else {CHECK(p.n.entry_count==0);CHECK(export_shape(&a.bytes,NULL));}sol_wasm_scalar_output_free(&a);sol_wasm_scalar_output_free(&b);}pipeline_free(&p);fixture_free(&f);}
static void test_rejections(void){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/p42_scalar_internal",SOL_TEST_SOURCE_DIR);Fixture f;Pipeline p;fixture_init(&f);pipeline_init(&p);CHECK(fixture_load(&f,directory));CHECK(pipeline_build(&f,&p,"scalar",SOL_MIR_PROGRAM_ROOT_INTERNAL_FIXTURE));if(p.l.authentication){const char*bad[]={"","relative","/tmp/./scalar","/tmp/../scalar", "/Users/jsobotka/code/sol-lang/tests/conformance/p42_scalar_internal_suffix"};for(size_t i=0;i<sizeof bad/sizeof*bad;i++){SolWasmScalarOutput o;sol_wasm_scalar_output_init(&o);SolWasmScalarBuildRequest r={&p.l,bad[i],NULL};CHECK(sol_wasm_scalar_build_scalar(&r,&o,NULL)==SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE&&o.bytes.bytes==NULL&&o.bytes.count==0);sol_wasm_scalar_output_free(&o);}SolWasmScalarOutput o;sol_wasm_scalar_output_init(&o);SolWasmScalarBuildRequest r={&p.l,directory,NULL};CHECK(sol_wasm_scalar_build_scalar(&r,&o,NULL)==SOL_WASM_SCALAR_OK);p.l.authentication^=1;CHECK(sol_wasm_scalar_build_scalar(&r,&o,NULL)==SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE&&o.bytes.bytes==NULL);p.l.authentication^=1;if(p.l.image_edge_count){SolMirRuntimeLoweredImageEdge saved=p.l.image_edges[0];p.l.image_edges[0].source=SOL_MIR_RUNTIME_LOWERED_NONE;CHECK(sol_wasm_scalar_build_scalar(&r,&o,NULL)==SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE);p.l.image_edges[0]=saved;}SolMirTargetDescriptor saved_target=p.c.layout.target;p.c.layout.target.pointer_size=8;CHECK(sol_wasm_scalar_build_scalar(&r,&o,NULL)==SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE);p.c.layout.target=saved_target;sol_wasm_scalar_output_free(&o);}pipeline_free(&p);fixture_free(&f);}
static bool compound_cleanup_order(const Pipeline*p){const SolMirMaterialization*m=&p->c.materialization;for(size_t i=0;i<m->instruction_count;i++)if(m->instructions[i].kind==SOL_MIR_INST_COMPOUND_UPDATE){const SolMirRuntimeLoweredImageInstruction*r=&p->l.image_instructions[i];if(r->cleanup_event>=p->q.event_count)return false;const SolMirRuntimeCleanupEvent*e=&p->q.events[r->cleanup_event];const SolMirRuntimeCleanupTransition*t=NULL;for(size_t q=0;q<e->transitions.count;q++){const SolMirRuntimeCleanupTransition*x=&p->q.transitions[e->transitions.offset+q];if(x->outcome==SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE){if(t)return false;t=x;}}if(!t||t->actions.count<3)return false;bool temp=false,cleanup=false;for(size_t q=0;q<t->actions.count;q++){const SolMirRuntimeCleanupAction*a=&p->q.actions[t->actions.offset+q];if(q+1==t->actions.count){if(a->kind!=SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE)return false;continue;}if(a->kind==SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY)temp=true;else if(temp&&(a->kind==SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PLACE||a->kind==SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_SCOPE||a->kind==SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_REGION))cleanup=true;}bool store=false,drop=false;const SolMirMaterializedBlock*b=&m->blocks[m->instructions[i].block];for(size_t q=0;q<b->instructions.count;q++){const SolMirMaterializedInstruction*x=&m->instructions[b->instructions.offset+q];if(b->instructions.offset+q<=i)continue;store|=x->kind==SOL_MIR_INST_STORE;drop|=x->kind==SOL_MIR_INST_DROP_IF_INITIALIZED||x->kind==SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED;}return temp&&cleanup&&store&&drop;}return false;}
static void test_compound_overflow(void){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/p42_scalar_compound_overflow",SOL_TEST_SOURCE_DIR);Fixture f;Pipeline p;fixture_init(&f);pipeline_init(&p);CHECK(fixture_load(&f,directory));CHECK(pipeline_build(&f,&p,"launch",SOL_MIR_PROGRAM_ROOT_ENTRY));CHECK(compound_cleanup_order(&p));if(p.l.authentication&&p.n.entry_count==1){size_t instruction,site;CHECK(failure_for(&p,SOL_MIR_OPERATION_I64_ADD,true,&instruction,&site));SolWasmScalarOutput a,b;sol_wasm_scalar_output_init(&a);sol_wasm_scalar_output_init(&b);SolWasmScalarBuildRequest r={&p.l,directory,NULL};CHECK(sol_wasm_scalar_build_scalar(&r,&a,&f.d)==SOL_WASM_SCALAR_OK);CHECK(sol_wasm_scalar_build_scalar(&r,&b,&f.d)==SOL_WASM_SCALAR_OK);CHECK(a.bytes.count==b.bytes.count&&!memcmp(a.bytes.bytes,b.bytes.bytes,a.bytes.count));CHECK(export_shape(&a.bytes,p.n.entries[0].symbol.bytes));Provenance records[8];size_t count=0,index=0;CHECK(provenance_decode(&a.bytes,records,8,&count)&&failure_record(&p,records,count,site,&index));if(index<count)CHECK(invoke_named(&a.bytes,p.n.entries[0].symbol.bytes,0,2,(int32_t)(index+1)));sol_wasm_scalar_output_free(&a);sol_wasm_scalar_output_free(&b);}pipeline_free(&p);fixture_free(&f);}
static void test_compound_rejection(void){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/p42_scalar_internal",SOL_TEST_SOURCE_DIR);Fixture f;Pipeline p;fixture_init(&f);pipeline_init(&p);CHECK(fixture_load(&f,directory));CHECK(pipeline_build(&f,&p,"compound",SOL_MIR_PROGRAM_ROOT_INTERNAL_FIXTURE));bool compound=false;for(size_t i=0;i<p.c.materialization.instruction_count;i++)compound|=p.c.materialization.instructions[i].kind==SOL_MIR_INST_COMPOUND_UPDATE;CHECK(compound);if(p.l.authentication){SolWasmScalarOutput o;sol_wasm_scalar_output_init(&o);SolWasmScalarBuildRequest r={&p.l,directory,NULL};CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==SOL_WASM_SCALAR_OK);sol_wasm_scalar_output_free(&o);}pipeline_free(&p);fixture_free(&f);}

static bool pipeline_build_roots(Fixture*f,Pipeline*x,const SolMirProgramRoot*roots,size_t count){SolMirTargetDescriptor t=sol_mir_target_wasm32();return sol_mir_concrete_program_build(&(SolMirConcreteBuildRequest){&f->ir,roots,count,NULL,0,&t,NULL},&x->c,&f->d)==SOL_MIR_CONCRETE_BUILD_SUCCEEDED&&sol_mir_runtime_conventions_build(&(SolMirRuntimeConventionsBuildRequest){&x->c,NULL},&x->n,&f->d)==SOL_MIR_RUNTIME_CONVENTIONS_BUILD_SUCCEEDED&&sol_mir_runtime_values_build(&(SolMirRuntimeValuesBuildRequest){&x->n,NULL},&x->v,&f->d)==SOL_MIR_RUNTIME_VALUES_BUILD_SUCCEEDED&&sol_mir_runtime_cleanup_build(&(SolMirRuntimeCleanupBuildRequest){&x->n,&x->v,NULL},&x->q,&f->d)==SOL_MIR_RUNTIME_CLEANUP_BUILD_SUCCEEDED&&sol_mir_runtime_host_abi_build(&(SolMirRuntimeHostAbiBuildRequest){&x->n,&x->v,&x->q,NULL},&x->a,&f->d)==SOL_MIR_RUNTIME_HOST_ABI_BUILD_SUCCEEDED&&sol_mir_runtime_handler_abi_build(&(SolMirRuntimeHandlerAbiBuildRequest){&x->n,&x->v,&x->q,&x->a,NULL},&x->h,&f->d)==SOL_MIR_RUNTIME_HANDLER_ABI_BUILD_SUCCEEDED&&sol_mir_runtime_lowered_program_build(&(SolMirRuntimeLoweredProgramBuildRequest){&x->n,&x->v,&x->q,&x->a,&x->h,NULL},&x->l,&f->d)==SOL_MIR_RUNTIME_LOWERED_PROGRAM_BUILD_SUCCEEDED;}
static const SolMirOperationArithmeticPlan*plan_at(const Pipeline*p,size_t instruction){if(instruction>=p->l.image_instruction_count)return NULL;const SolMirRuntimeLoweredImageInstruction*r=&p->l.image_instructions[instruction];if(r->plan>=p->l.semantic_plan_count)return NULL;const SolMirRuntimeLoweredSemanticPlan*s=&p->l.semantic_plans[r->plan];return s->state==SOL_MIR_RUNTIME_LOWERED_PRESENT&&s->arena==SOL_MIR_RUNTIME_LOWERED_SEMANTIC_ARITHMETIC&&s->plan<p->c.operations.arithmetic_count?&p->c.operations.arithmetic[s->plan]:NULL;}
static bool failure_for(const Pipeline*p,SolMirOperationOpcode opcode,bool compound,size_t*instruction,size_t*site){bool found=false;size_t latest=0;for(size_t i=0;i<p->c.materialization.instruction_count;i++){const SolMirOperationArithmeticPlan*plan=plan_at(p,i);if(!plan||plan->opcode!=opcode||plan->compound!=compound)continue;const SolMirRuntimeLoweredImageInstruction*r=&p->l.image_instructions[i];if(r->failure_site>=p->n.failure_site_count)return false;const SolMirRuntimeFailureSite*f=&p->n.failure_sites[r->failure_site];if(f->origin_kind!=SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_ARITHMETIC||f->instruction!=i||f->owner!=plan->image)return false;if(!found||f->source.start>latest){*instruction=i;*site=r->failure_site;latest=f->source.start;found=true;}}return found;}
static bool failure_record(const Pipeline*p,const Provenance*records,size_t count,size_t site,size_t*record){if(site>=p->n.failure_site_count||p->n.entry_count!=1)return false;const SolMirRuntimeFailureSite*f=&p->n.failure_sites[site];const char*symbol=p->c.linkage.callables[p->n.entries[0].callable].symbol.bytes;size_t found=0;for(size_t i=0;i<count;i++){const Provenance*r=&records[i];if(r->tag!=3||r->kind!=f->origin_kind||r->path_length!=8||memcmp(r->path,"main.sol",8)||r->start!=f->source.start||r->end!=f->source.end||r->symbol_length!=strlen(symbol)||memcmp(r->symbol,symbol,r->symbol_length))continue;*record=i;++found;}return found==1;}
static void test_arithmetic_failure(const char*leaf,SolMirOperationOpcode opcode,bool compound,int32_t code){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/%s",SOL_TEST_SOURCE_DIR,leaf);Fixture f;Pipeline p;fixture_init(&f);pipeline_init(&p);CHECK(fixture_load(&f,directory));CHECK(pipeline_build(&f,&p,"launch",SOL_MIR_PROGRAM_ROOT_ENTRY));if(p.l.authentication&&p.n.entry_count==1){size_t instruction,site;CHECK(failure_for(&p,opcode,compound,&instruction,&site));SolWasmScalarOutput a,b;sol_wasm_scalar_output_init(&a);sol_wasm_scalar_output_init(&b);SolWasmScalarBuildRequest r={&p.l,directory,NULL};CHECK(sol_wasm_scalar_build_scalar(&r,&a,&f.d)==SOL_WASM_SCALAR_OK);CHECK(sol_wasm_scalar_build_scalar(&r,&b,&f.d)==SOL_WASM_SCALAR_OK);CHECK(a.bytes.count==b.bytes.count&&!memcmp(a.bytes.bytes,b.bytes.bytes,a.bytes.count));CHECK(sol_wasm_scalar_validate_scalar(&a.bytes)==SOL_WASM_SCALAR_OK);CHECK(export_shape(&a.bytes,p.n.entries[0].symbol.bytes));Provenance records[32];size_t count=0,index=0;CHECK(provenance_decode(&a.bytes,records,32,&count));CHECK(failure_record(&p,records,count,site,&index));if(index<count)CHECK(invoke_named(&a.bytes,p.n.entries[0].symbol.bytes,0,code,(int32_t)(index+1)));sol_wasm_scalar_output_free(&a);sol_wasm_scalar_output_free(&b);}pipeline_free(&p);fixture_free(&f);}
static bool copy_file(const char*from,const char*to){FILE*in=fopen(from,"rb"),*out=to?fopen(to,"wb"):NULL;char buffer[1024];bool ok=in&&out;size_t n;while(ok&&(n=fread(buffer,1,sizeof buffer,in))!=0)ok=fwrite(buffer,1,n,out)==n;ok=ok&&in&&!ferror(in)&&out&&!ferror(out);if(in)fclose(in);if(out)fclose(out);return ok;}
static bool build_entry_bytes(const char*directory,SolWasmScalarOutput*out,Fixture*f,Pipeline*p){if(!fixture_load(f,directory)||!pipeline_build(f,p,"launch",SOL_MIR_PROGRAM_ROOT_ENTRY)||p->n.entry_count!=1)return false;SolWasmScalarBuildRequest r={&p->l,directory,NULL};return sol_wasm_scalar_build_scalar(&r,out,&f->d)==SOL_WASM_SCALAR_OK;}
static bool records_equal(const Provenance*a,const Provenance*b,size_t count){for(size_t i=0;i<count;i++)if(a[i].tag!=b[i].tag||a[i].kind!=b[i].kind||a[i].path_length!=b[i].path_length||a[i].start!=b[i].start||a[i].end!=b[i].end||a[i].symbol_length!=b[i].symbol_length||a[i].ordinal!=b[i].ordinal||memcmp(a[i].path,b[i].path,a[i].path_length)||memcmp(a[i].symbol,b[i].symbol,a[i].symbol_length))return false;return true;}
static bool test_artifact_parent(void){struct stat info;if(SOL_TEST_BINARY_DIR[0]!='/')return false;if(mkdir(SOL_TEST_BINARY_DIR,0700)==0)return true;return errno==EEXIST&&stat(SOL_TEST_BINARY_DIR,&info)==0&&S_ISDIR(info.st_mode);}
static char*test_artifact_root(const char*name){size_t size=strlen(SOL_TEST_BINARY_DIR)+strlen(name)+14;char*path=malloc(size);if(path==NULL||snprintf(path,size,"%s/p42-%s-XXXXXX",SOL_TEST_BINARY_DIR,name)<0){free(path);return NULL;}if(mkdtemp(path)==NULL){free(path);return NULL;}return path;}
static char*joined_path(const char*directory,const char*name){size_t size=strlen(directory)+strlen(name)+2;char*path=malloc(size);if(path==NULL||snprintf(path,size,"%s/%s",directory,name)<0){free(path);return NULL;}return path;}
static void test_relocated_canonicality(void){Fixture fa,fb;Pipeline pa,pb;SolWasmScalarOutput oa,ob;char*left=NULL,*right=NULL,*from=NULL,*a=NULL,*b=NULL;bool copied_a=false,copied_b=false;fixture_init(&fa);fixture_init(&fb);pipeline_init(&pa);pipeline_init(&pb);sol_wasm_scalar_output_init(&oa);sol_wasm_scalar_output_init(&ob);CHECK(test_artifact_parent());if(test_artifact_parent()){left=test_artifact_root("left");right=test_artifact_root("right");}CHECK(left!=NULL&&right!=NULL&&strcmp(left,right));if(left!=NULL&&right!=NULL){from=joined_path(SOL_TEST_SOURCE_DIR,"tests/conformance/p42_scalar_call_nested_overflow/main.sol");a=joined_path(left,"main.sol");b=joined_path(right,"main.sol");CHECK(from!=NULL&&a!=NULL&&b!=NULL);if(from&&a)copied_a=copy_file(from,a);if(from&&b)copied_b=copy_file(from,b);CHECK(copied_a);CHECK(copied_b);bool built_a=false,built_b=false;if(copied_a)built_a=build_entry_bytes(left,&oa,&fa,&pa);if(copied_b)built_b=build_entry_bytes(right,&ob,&fb,&pb);CHECK(built_a);CHECK(built_b);if(built_a&&built_b){CHECK(!strcmp(pa.n.entries[0].symbol.bytes,pb.n.entries[0].symbol.bytes));CHECK(oa.bytes.count==ob.bytes.count&&!memcmp(oa.bytes.bytes,ob.bytes.bytes,oa.bytes.count)&&usage_equal(&oa.usage,&ob.usage));Provenance ra[16],rb[16];size_t na=0,nb=0;CHECK(provenance_decode(&oa.bytes,ra,16,&na)&&provenance_decode(&ob.bytes,rb,16,&nb)&&na==nb&&records_equal(ra,rb,na));}}sol_wasm_scalar_output_free(&oa);sol_wasm_scalar_output_free(&ob);pipeline_free(&pa);pipeline_free(&pb);fixture_free(&fa);fixture_free(&fb);if(copied_a)(void)unlink(a);if(copied_b)(void)unlink(b);if(left)(void)rmdir(left);if(right)(void)rmdir(right);free(from);free(a);free(b);free(left);free(right);}
static void test_internal_root_order(void){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/p42_scalar_internal",SOL_TEST_SOURCE_DIR);Fixture f;Pipeline a,b;fixture_init(&f);pipeline_init(&a);pipeline_init(&b);CHECK(fixture_load(&f,directory));SolMirProgramRoot ab[]={{named(&f.ir,"scalar"),SOL_MIR_PROGRAM_ROOT_INTERNAL_FIXTURE},{named(&f.ir,"compound"),SOL_MIR_PROGRAM_ROOT_INTERNAL_FIXTURE}},ba[]={{named(&f.ir,"compound"),SOL_MIR_PROGRAM_ROOT_INTERNAL_FIXTURE},{named(&f.ir,"scalar"),SOL_MIR_PROGRAM_ROOT_INTERNAL_FIXTURE}};CHECK(pipeline_build_roots(&f,&a,ab,2)&&pipeline_build_roots(&f,&b,ba,2));SolWasmScalarOutput oa,ob;sol_wasm_scalar_output_init(&oa);sol_wasm_scalar_output_init(&ob);SolWasmScalarBuildRequest ra={&a.l,directory,NULL},rb={&b.l,directory,NULL};CHECK(sol_wasm_scalar_build_scalar(&ra,&oa,&f.d)==SOL_WASM_SCALAR_OK&&sol_wasm_scalar_build_scalar(&rb,&ob,&f.d)==SOL_WASM_SCALAR_OK);CHECK(export_shape(&oa.bytes,NULL)&&export_shape(&ob.bytes,NULL));CHECK(oa.bytes.count==ob.bytes.count&&!memcmp(oa.bytes.bytes,ob.bytes.bytes,oa.bytes.count));sol_wasm_scalar_output_free(&oa);sol_wasm_scalar_output_free(&ob);pipeline_free(&a);pipeline_free(&b);fixture_free(&f);}
static void test_provenance_limit(void){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/p42_scalar_add_overflow",SOL_TEST_SOURCE_DIR);Fixture f;Pipeline p;fixture_init(&f);pipeline_init(&p);CHECK(fixture_load(&f,directory)&&pipeline_build(&f,&p,"launch",SOL_MIR_PROGRAM_ROOT_ENTRY));SolWasmScalarLimits limits=sol_wasm_scalar_default_limits();limits.max_provenance_records=2;SolWasmScalarOutput o;sol_wasm_scalar_output_init(&o);SolWasmScalarBuildRequest r={&p.l,directory,&limits};CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==SOL_WASM_SCALAR_RESOURCE_EXHAUSTED&&o.bytes.bytes==NULL&&o.bytes.count==0);sol_wasm_scalar_output_free(&o);pipeline_free(&p);fixture_free(&f);}
static bool failure_record_for_site(const Pipeline*,const Provenance*,size_t,size_t,size_t*);
static void test_call_catalog(const char*leaf,bool cycle,size_t depth,int64_t expected){
    char directory[512]; snprintf(directory,sizeof directory,"%s/tests/conformance/%s",SOL_TEST_SOURCE_DIR,leaf);
    Fixture f; Pipeline p; fixture_init(&f); pipeline_init(&p);
    CHECK(fixture_load(&f,directory)); CHECK(pipeline_build(&f,&p,"launch",SOL_MIR_PROGRAM_ROOT_ENTRY));
    if(p.l.authentication){
        SolWasmScalarBuildRequest r={&p.l,directory,NULL}; SolWasmScalarTestCallCatalogEntry rows[8]; SolWasmScalarTestCallCatalog summary;
        CHECK(sol_wasm_scalar_test_call_catalog(&r,rows,8,&summary)==SOL_WASM_SCALAR_OK);
        CHECK(summary.calls==p.n.call_count&&summary.edges==p.n.call_count&&summary.work_bytes>0&&summary.has_cycle==cycle&&summary.longest_chain==(cycle?0:depth));
        for(size_t i=0;i<summary.calls&&i<8;i++){
            const SolMirRuntimeCall*c=&p.n.calls[i]; const SolMirMaterializedTerminator*t=&p.c.materialization.blocks[c->block].terminator;
            bool self=cycle&&c->internal<p.c.linkage.callable_count&&p.c.linkage.callables[c->internal].instance==c->image;
            CHECK(rows[i].call==i&&rows[i].caller_image==c->image&&rows[i].caller_block==c->block&&rows[i].callee_callable==c->internal&&rows[i].signature==c->signature&&rows[i].operand_count==c->operands.count&&rows[i].result_class==p.n.signatures[c->signature].result_class&&rows[i].normal_edge==t->normal_edge&&rows[i].failure_edge==t->failure_edge&&rows[i].failure_site==c->failure_site&&rows[i].cyclic==self&&rows[i].chain_depth<=(cycle?0:depth));
            for(size_t q=0;q<c->operands.count;q++){SolMirMaterializedTemporaryId temporary=SOL_MIR_MATERIALIZED_NONE;CHECK(sol_wasm_scalar_test_call_catalog_operand(&r,i,q,&temporary)&&temporary==p.n.operands[c->operands.offset+q].value.id&&temporary==p.c.materialization.call_arguments[t->arguments.offset+q].temporary);}
        }
        SolWasmScalarOutput o; sol_wasm_scalar_output_init(&o); o.bytes.bytes=malloc(1); o.bytes.count=o.bytes.bytes?1:0;
        if(!cycle){
            CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==SOL_WASM_SCALAR_OK);
            if(p.n.entry_count==1) CHECK(export_shape(&o.bytes,p.n.entries[0].symbol.bytes));
            if(p.n.entry_count==1) CHECK(invoke_named(&o.bytes,p.n.entries[0].symbol.bytes,expected,0,0));
        }else {
            CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==SOL_WASM_SCALAR_OK);
            Provenance records[32]; size_t count=0,rank=0,site=SIZE_MAX;
            for(size_t i=0;i<summary.calls;i++) if(rows[i].cyclic) site=rows[i].failure_site;
            CHECK(provenance_decode(&o.bytes,records,32,&count)
                && failure_record_for_site(&p,records,count,site,&rank));
            CHECK(invoke_named(&o.bytes,p.n.entries[0].symbol.bytes,0,7,(int32_t)(rank+1)));
        }
        sol_wasm_scalar_output_free(&o);
        SolWasmScalarLimits limits=sol_wasm_scalar_default_limits(); limits.max_work_bytes=summary.work_bytes; r.limits=&limits;
        sol_wasm_scalar_output_init(&o);
        CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==SOL_WASM_SCALAR_RESOURCE_EXHAUSTED);
        sol_wasm_scalar_output_free(&o);
        if(summary.work_bytes>0){limits.max_work_bytes=summary.work_bytes-1;sol_wasm_scalar_output_init(&o);CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==SOL_WASM_SCALAR_RESOURCE_EXHAUSTED&&o.bytes.count==0);sol_wasm_scalar_output_free(&o);}
        size_t attempt=sol_wasm_scalar_test_allocation_attempts(); sol_wasm_scalar_test_fail_allocation_after(attempt+1); r.limits=NULL; sol_wasm_scalar_output_init(&o);
        CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==SOL_WASM_SCALAR_ALLOCATION_FAILED&&o.bytes.count==0); sol_wasm_scalar_test_fail_allocation_after(0); sol_wasm_scalar_output_free(&o);
    }
    pipeline_free(&p); fixture_free(&f);
}

static bool failure_record_for_site(const Pipeline*p,const Provenance*records,size_t count,size_t site,size_t*record){if(site>=p->n.failure_site_count)return false;const SolMirRuntimeFailureSite*f=&p->n.failure_sites[site];const char*symbol=NULL;for(size_t i=0;i<p->c.linkage.callable_count;i++)if(p->c.linkage.callables[i].instance==f->owner){if(symbol!=NULL)return false;symbol=p->c.linkage.callables[i].symbol.bytes;}size_t found=0;if(symbol==NULL)return false;for(size_t i=0;i<count;i++){const Provenance*r=&records[i];if(r->tag!=3||r->kind!=f->origin_kind||r->path_length!=8||memcmp(r->path,"main.sol",8)||r->start!=f->source.start||r->end!=f->source.end||r->symbol_length!=strlen(symbol)||memcmp(r->symbol,symbol,r->symbol_length))continue;*record=i;++found;}return found==1;}
static SolMirLinkageCallableId linked_named(const Fixture*f,const Pipeline*p,const char*name){SolIrCallableId ir=named(&f->ir,name);for(size_t i=0;i<p->c.linkage.callable_count;i++){SolMirPlanInstanceId image=p->c.linkage.callables[i].instance;if(image<p->c.plan.instance_count&&p->c.plan.instances[image].callable==ir)return i;}return SOL_MIR_LINKAGE_NONE;}
static bool failure_for_callable(const Pipeline*p,SolMirLinkageCallableId callable,SolMirOperationOpcode opcode,size_t*instruction,size_t*site){if(callable>=p->c.linkage.callable_count)return false;SolMirPlanInstanceId image=p->c.linkage.callables[callable].instance;for(size_t i=0;i<p->c.materialization.instruction_count;i++){const SolMirOperationArithmeticPlan*plan=plan_at(p,i);if(plan==NULL||plan->image!=image||plan->opcode!=opcode)continue;const SolMirRuntimeLoweredImageInstruction*row=&p->l.image_instructions[i];if(row->failure_site>=p->n.failure_site_count)return false;const SolMirRuntimeFailureSite*f=&p->n.failure_sites[row->failure_site];if(f->origin_kind!=SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_ARITHMETIC||f->owner!=image||f->instruction!=i)return false;*instruction=i;*site=row->failure_site;return true;}return false;}
static bool scalar_failure_call_cleanup(const Pipeline*p,SolMirLinkageCallableId caller,bool require_actions){const SolMirMaterialization*m=&p->c.materialization;if(caller>=p->c.linkage.callable_count)return false;SolMirPlanInstanceId image=p->c.linkage.callables[caller].instance;bool found=false;for(size_t i=0;i<p->n.call_count;i++){const SolMirRuntimeCall*call=&p->n.calls[i];if(call->image!=image)continue;if(call->block>=p->l.image_terminator_count||call->block>=m->block_count)return false;const SolMirMaterializedTerminator*term=&m->blocks[call->block].terminator;const SolMirRuntimeLoweredImageTerminator*row=&p->l.image_terminators[call->block];if(term->kind!=SOL_MIR_TERM_INVOKE||term->normal_edge>=m->edge_count||term->failure_edge>=m->edge_count||row->cleanup_event>=p->q.event_count)return false;const SolMirRuntimeCleanupEvent*event=&p->q.events[row->cleanup_event];const SolMirRuntimeCleanupTransition*normal=NULL,*failure=NULL;for(size_t q=0;q<event->transitions.count;q++){const SolMirRuntimeCleanupTransition*t=&p->q.transitions[event->transitions.offset+q];if(t->edge_role==SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_NORMAL)normal=t;else if(t->edge_role==SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_FAILURE)failure=t;else return false;}size_t target=m->edges[term->failure_edge].block;if(normal==NULL||failure==NULL||normal->outcome!=SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL||failure->outcome!=SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE||target>=m->block_count||m->blocks[target].terminator.kind!=SOL_MIR_TERM_RESUME_FAILURE||m->edges[term->failure_edge].arguments.count!=0||failure->actions.offset>p->q.action_count||failure->actions.count>p->q.action_count-failure->actions.offset||(require_actions&&failure->actions.count==0))return false;for(size_t q=0;q<failure->actions.count;q++){const SolMirRuntimeCleanupAction*a=&p->q.actions[failure->actions.offset+q];if((a->flags&SOL_MIR_RUNTIME_CLEANUP_ACTION_NORMAL_ONLY)!=0)return false;switch(a->kind){case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY:case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PLACE:case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PARAMETER:case SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_SCOPE:case SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_REGION:case SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE:break;default:return false;}}found=true;}return found;}
static bool invoke_reset_instance(const SolWasmBackendBytes *bytes, const char *bad_name,
    const char *good_name, int64_t first_value, int32_t code, int32_t site) {
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine ? wasm_store_new(engine) : NULL;
    wasm_byte_vec_t input = {bytes->count, (wasm_byte_t *)bytes->bytes};
    wasm_module_t *module = store ? wasm_module_new(store, &input) : NULL;
    wasm_exporttype_vec_t types; wasm_extern_vec_t exports = WASM_EMPTY_VEC, none = WASM_EMPTY_VEC;
    wasm_instance_t *instance = NULL; wasm_trap_t *trap = NULL;
    size_t bad_index = SIZE_MAX, good_index = SIZE_MAX, code_index = SIZE_MAX, site_index = SIZE_MAX;
    bool ok = module != NULL;
    if (ok) {
        wasm_module_exports(module, &types);
        for (size_t i = 0; i < types.size; ++i) {
            const wasm_name_t *name = wasm_exporttype_name(types.data[i]);
            wasm_externkind_t kind = wasm_externtype_kind(wasm_exporttype_type(types.data[i]));
            if (kind == WASM_EXTERN_FUNC) {
                if (name_equal(name, bad_name)) bad_index = i;
                if (name_equal(name, good_name)) good_index = i;
            } else if (name_equal(name, SOL_WASM_SCALAR_FAILURE_CODE_EXPORT) && kind == WASM_EXTERN_GLOBAL) code_index = i;
            else if (name_equal(name, SOL_WASM_SCALAR_FAILURE_SITE_EXPORT) && kind == WASM_EXTERN_GLOBAL) site_index = i;
        }
        ok = bad_index != SIZE_MAX && good_index != SIZE_MAX && code_index != SIZE_MAX && site_index != SIZE_MAX;
        wasm_exporttype_vec_delete(&types);
    }
    if (ok) instance = wasm_instance_new(store, module, &none, &trap);
    if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
    if (ok && instance) {
        wasm_instance_exports(instance, &exports);
        wasm_func_t *bad = wasm_extern_as_func(exports.data[bad_index]);
        wasm_func_t *good = wasm_extern_as_func(exports.data[good_index]);
        wasm_global_t *failure_code = wasm_extern_as_global(exports.data[code_index]);
        wasm_global_t *failure_site = wasm_extern_as_global(exports.data[site_index]);
        wasm_val_t result[1], first_code, first_site, second_code, second_site;
        wasm_val_vec_t arguments = WASM_EMPTY_VEC, results = WASM_ARRAY_VEC(result);
        ok = bad && good && failure_code && failure_site;
        if (ok) trap = wasm_func_call(bad, &arguments, &results);
        if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
        if (ok) {
            wasm_global_get(failure_code, &first_code); wasm_global_get(failure_site, &first_site);
            ok = result[0].kind == WASM_I64 && result[0].of.i64 == first_value
                && first_code.kind == WASM_I32 && first_code.of.i32 == code
                && first_site.kind == WASM_I32 && first_site.of.i32 == site;
        }
        if (ok) {
            wasm_val_t stale_code = {.kind = WASM_I32, .of.i32 = 99};
            wasm_val_t stale_site = {.kind = WASM_I32, .of.i32 = 101};
            wasm_global_set(failure_code, &stale_code); wasm_global_set(failure_site, &stale_site);
            trap = wasm_func_call(good, &arguments, &results);
        }
        if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
        if (ok) {
            wasm_global_get(failure_code, &second_code); wasm_global_get(failure_site, &second_site);
            ok = result[0].kind == WASM_I64 && result[0].of.i64 == 37
                && second_code.kind == WASM_I32 && second_code.of.i32 == 0
                && second_site.kind == WASM_I32 && second_site.of.i32 == 0;
        }
    }
    wasm_extern_vec_delete(&exports); if (instance) wasm_instance_delete(instance);
    if (module) wasm_module_delete(module); if (store) wasm_store_delete(store);
    if (engine) wasm_engine_delete(engine); return ok;
}
static bool scalar_failure_all_call_cleanup(const Pipeline*p){if(p->n.call_count==0)return false;for(size_t i=0;i<p->n.call_count;i++){SolMirLinkageCallableId caller=SOL_MIR_LINKAGE_NONE;for(size_t q=0;q<p->c.linkage.callable_count;q++)if(p->c.linkage.callables[q].instance==p->n.calls[i].image){if(caller!=SOL_MIR_LINKAGE_NONE)return false;caller=q;}if(caller==SOL_MIR_LINKAGE_NONE||!scalar_failure_call_cleanup(p,caller,false))return false;}return true;}
static bool scalar_failure_arithmetic_cleanup(const Pipeline*p,size_t instruction){if(instruction>=p->l.image_instruction_count)return false;const SolMirRuntimeLoweredImageInstruction*row=&p->l.image_instructions[instruction];if(row->cleanup_event>=p->q.event_count)return false;const SolMirRuntimeCleanupEvent*event=&p->q.events[row->cleanup_event];const SolMirRuntimeCleanupTransition*failure=NULL;for(size_t i=0;i<event->transitions.count;i++){const SolMirRuntimeCleanupTransition*t=&p->q.transitions[event->transitions.offset+i];if(t->outcome==SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE){if(failure)return false;failure=t;}}if(failure==NULL||failure->actions.count==0||failure->actions.offset>p->q.action_count||failure->actions.count>p->q.action_count-failure->actions.offset)return false;for(size_t i=0;i<failure->actions.count;i++){const SolMirRuntimeCleanupAction*a=&p->q.actions[failure->actions.offset+i];if((a->flags&SOL_MIR_RUNTIME_CLEANUP_ACTION_NORMAL_ONLY)!=0)return false;if(i+1==failure->actions.count){if(a->kind!=SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE)return false;continue;}switch(a->kind){case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY:case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PLACE:case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PARAMETER:case SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_SCOPE:case SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_REGION:break;default:return false;}}return true;}
static void test_call_failure_fixture(void){struct {const char*leaf;SolMirOperationOpcode opcode;int32_t code;bool nested;} cases[]={{"p42_scalar_call_leaf_overflow",SOL_MIR_OPERATION_I64_ADD,2,false},{"p42_scalar_call_leaf_divzero",SOL_MIR_OPERATION_I64_DIV,3,false},{"p42_scalar_call_nested_overflow",SOL_MIR_OPERATION_I64_ADD,2,true},{"p42_scalar_call_nested_divzero",SOL_MIR_OPERATION_I64_DIV,3,true}};for(size_t c=0;c<sizeof cases/sizeof*cases;c++){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/%s",SOL_TEST_SOURCE_DIR,cases[c].leaf);Fixture f;Pipeline p;SolWasmScalarOutput o;fixture_init(&f);pipeline_init(&p);sol_wasm_scalar_output_init(&o);CHECK(fixture_load(&f,directory));CHECK(pipeline_build(&f,&p,"launch",SOL_MIR_PROGRAM_ROOT_ENTRY));SolMirLinkageCallableId leaf=linked_named(&f,&p,"leaf");size_t instruction=0,site=0,record=0;CHECK(leaf!=SOL_MIR_LINKAGE_NONE&&failure_for_callable(&p,leaf,cases[c].opcode,&instruction,&site));CHECK(scalar_failure_all_call_cleanup(&p));CHECK(scalar_failure_arithmetic_cleanup(&p,instruction));if(cases[c].nested){CHECK(p.n.call_count==2);size_t resumes=0;for(size_t i=0;i<p.c.materialization.block_count;i++)resumes+=p.c.materialization.blocks[i].terminator.kind==SOL_MIR_TERM_RESUME_FAILURE;CHECK(resumes==2);}SolWasmScalarBuildRequest r={&p.l,directory,NULL};CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==SOL_WASM_SCALAR_OK);Provenance records[32];size_t count=0;CHECK(provenance_decode(&o.bytes,records,32,&count));CHECK(failure_record_for_site(&p,records,count,site,&record));if(record<count)CHECK(invoke_named(&o.bytes,p.n.entries[0].symbol.bytes,0,cases[c].code,(int32_t)(record+1)));sol_wasm_scalar_output_free(&o);pipeline_free(&p);fixture_free(&f);}}
static void test_call_failure_reset(void){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/p42_scalar_call_reset",SOL_TEST_SOURCE_DIR);Fixture f;Pipeline p;SolWasmScalarOutput o;fixture_init(&f);pipeline_init(&p);sol_wasm_scalar_output_init(&o);CHECK(fixture_load(&f,directory));CHECK(pipeline_build(&f,&p,"launch",SOL_MIR_PROGRAM_ROOT_ENTRY));SolWasmScalarBuildRequest r={&p.l,directory,NULL};CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==SOL_WASM_SCALAR_OK);CHECK(p.n.entry_count==1&&invoke_named(&o.bytes,p.n.entries[0].symbol.bytes,37,0,0));CHECK(p.n.entry_count==1&&invoke_reset_instance(&o.bytes,p.n.entries[0].symbol.bytes,p.n.entries[0].symbol.bytes,37,0,0));sol_wasm_scalar_output_free(&o);pipeline_free(&p);fixture_free(&f);}
static bool write_chain_source(const char*path,size_t edges){FILE*s=fopen(path,"w");if(s==NULL||fprintf(s,"module conformance.p42_scalar_chain\n\n")<0){if(s)fclose(s);return false;}for(size_t i=0;i<=edges;i++){int written=i==edges?fprintf(s,"function f%zu() -> Int64 effects { pure } { return 1 }\n\n",i):fprintf(s,i==0?"@entry\npublic function f%zu() -> Int64 effects { pure } { return f%zu() }\n\n":"function f%zu() -> Int64 effects { pure } { return f%zu() }\n\n",i,i+1);if(written<0){fclose(s);return false;}}return fclose(s)==0;}
static void test_call_depth_boundary(size_t edges,SolWasmScalarResult expected){Fixture f;Pipeline p;SolWasmScalarOutput o;fixture_init(&f);pipeline_init(&p);sol_wasm_scalar_output_init(&o);char*directory=test_artifact_root(edges==64?"chain64":"chain65");char*source=directory?joined_path(directory,"main.sol"):NULL;CHECK(directory&&source&&write_chain_source(source,edges));if(directory&&source&&fixture_load(&f,directory)){CHECK(pipeline_build(&f,&p,"f0",SOL_MIR_PROGRAM_ROOT_ENTRY));SolWasmScalarBuildRequest r={&p.l,directory,NULL};SolWasmScalarTestCallCatalog summary;CHECK(sol_wasm_scalar_test_call_catalog(&r,NULL,0,&summary)==SOL_WASM_SCALAR_OK&&summary.calls==edges&&summary.edges==edges&&!summary.has_cycle&&summary.longest_chain==edges);CHECK(sol_wasm_scalar_build_scalar(&r,&o,&f.d)==expected);if(expected==SOL_WASM_SCALAR_OK)CHECK(p.n.entry_count==1&&invoke_named(&o.bytes,p.n.entries[0].symbol.bytes,1,0,0));else CHECK(o.bytes.bytes==NULL&&o.bytes.count==0);}sol_wasm_scalar_output_free(&o);pipeline_free(&p);fixture_free(&f);if(source)(void)unlink(source);if(directory)(void)rmdir(directory);free(source);free(directory);}
static void test_call_root_order(void){char directory[512];snprintf(directory,sizeof directory,"%s/tests/conformance/p42_scalar_call_nested",SOL_TEST_SOURCE_DIR);Fixture f;Pipeline left,right;SolWasmScalarOutput a,b;fixture_init(&f);pipeline_init(&left);pipeline_init(&right);sol_wasm_scalar_output_init(&a);sol_wasm_scalar_output_init(&b);CHECK(fixture_load(&f,directory));SolMirProgramRoot first[]={{named(&f.ir,"launch"),SOL_MIR_PROGRAM_ROOT_ENTRY},{named(&f.ir,"middle"),SOL_MIR_PROGRAM_ROOT_INTERNAL_FIXTURE}},second[]={{named(&f.ir,"middle"),SOL_MIR_PROGRAM_ROOT_INTERNAL_FIXTURE},{named(&f.ir,"launch"),SOL_MIR_PROGRAM_ROOT_ENTRY}};CHECK(pipeline_build_roots(&f,&left,first,2));CHECK(pipeline_build_roots(&f,&right,second,2));SolWasmScalarBuildRequest ra={&left.l,directory,NULL},rb={&right.l,directory,NULL};CHECK(sol_wasm_scalar_build_scalar(&ra,&a,&f.d)==SOL_WASM_SCALAR_OK);CHECK(sol_wasm_scalar_build_scalar(&rb,&b,&f.d)==SOL_WASM_SCALAR_OK);CHECK(left.n.entry_count==1&&right.n.entry_count==1&&export_shape(&a.bytes,left.n.entries[0].symbol.bytes)&&export_shape(&b.bytes,right.n.entries[0].symbol.bytes)&&a.bytes.count==b.bytes.count&&!memcmp(a.bytes.bytes,b.bytes.bytes,a.bytes.count));sol_wasm_scalar_output_free(&a);sol_wasm_scalar_output_free(&b);pipeline_free(&left);pipeline_free(&right);fixture_free(&f);}

static bool output_zero(const SolWasmScalarOutput *output) {
    return output->bytes.bytes == NULL && output->bytes.count == 0
        && !memcmp(&output->usage, &(SolWasmScalarUsage){0}, sizeof output->usage);
}
static bool usage_equal(const SolWasmScalarUsage *left, const SolWasmScalarUsage *right) {
    return left->functions == right->functions && left->blocks == right->blocks
        && left->edges == right->edges && left->values == right->values
        && left->locals == right->locals && left->generated_nodes == right->generated_nodes
        && left->provenance_records == right->provenance_records
        && left->work_bytes == right->work_bytes && left->scratch_bytes == right->scratch_bytes
        && left->owned_bytes == right->owned_bytes && left->output_bytes == right->output_bytes;
}
static void test_limits_and_usage(void) {
    char directory[512]; snprintf(directory, sizeof directory, "%s/tests/conformance/p42_scalar", SOL_TEST_SOURCE_DIR);
    Fixture f; Pipeline p; SolWasmScalarOutput o; fixture_init(&f); pipeline_init(&p); sol_wasm_scalar_output_init(&o);
    CHECK(fixture_load(&f, directory) && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY));
    SolWasmScalarLimits zero = {0}; SolWasmScalarBuildRequest r = {&p.l, directory, &zero};
    CHECK(sol_wasm_scalar_build_scalar(&r, &o, &f.d) == SOL_WASM_SCALAR_OK);
    CHECK(o.usage.functions == p.c.linkage.callable_count + p.n.entry_count);
    CHECK(o.usage.locals >= p.c.materialization.value_count + p.c.materialization.temporary_count
        + p.c.materialization.local_count);
    SolWasmScalarUsage published = o.usage;
    size_t function_count = o.usage.functions, local_count = o.usage.locals;
    size_t generated_nodes = o.usage.generated_nodes, scratch_bytes = o.usage.scratch_bytes;
    size_t owned_bytes = o.usage.owned_bytes, output_bytes = o.usage.output_bytes;
    sol_wasm_scalar_output_free(&o);
    SolWasmScalarLimits partial = {0}; partial.max_functions = 1; r.limits = &partial;
    CHECK(sol_wasm_scalar_build_scalar(&r, &o, &f.d) == SOL_WASM_SCALAR_INVALID_ARGUMENT && output_zero(&o));
    SolWasmScalarLimits limited = sol_wasm_scalar_default_limits(); limited.max_functions = function_count - 1;
    r.limits = &limited;
    CHECK(sol_wasm_scalar_build_scalar(&r, &o, &f.d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&o));
    limited = sol_wasm_scalar_default_limits(); limited.max_locals = 1; r.limits = &limited;
    CHECK(sol_wasm_scalar_build_scalar(&r, &o, &f.d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&o));
#define CHECK_EXACT_LIMIT(limit_member, usage_member, measured) do { \
    sol_test_progress_phase("quota:" #limit_member, "limit-check", 2); \
    limited = sol_wasm_scalar_default_limits(); limited.limit_member = (measured); r.limits = &limited; \
    CHECK(sol_wasm_scalar_build_scalar(&r, &o, &f.d) == SOL_WASM_SCALAR_OK \
        && o.usage.usage_member == (measured) && usage_equal(&o.usage, &published)); \
    sol_test_progress_completed(1); \
    sol_wasm_scalar_output_free(&o); limited.limit_member = (measured) - 1; \
    CHECK(sol_wasm_scalar_build_scalar(&r, &o, &f.d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED \
        && output_zero(&o)); sol_wasm_scalar_output_free(&o); \
    sol_test_progress_completed(2); sol_test_progress_phase_end(); \
} while (0)
    CHECK_EXACT_LIMIT(max_functions, functions, function_count);
    CHECK_EXACT_LIMIT(max_locals, locals, local_count);
    CHECK_EXACT_LIMIT(max_generated_nodes, generated_nodes, generated_nodes);
    CHECK_EXACT_LIMIT(max_scratch_bytes, scratch_bytes, scratch_bytes);
    CHECK_EXACT_LIMIT(max_owned_bytes, owned_bytes, owned_bytes);
    CHECK_EXACT_LIMIT(max_output_bytes, output_bytes, output_bytes);
#undef CHECK_EXACT_LIMIT
    sol_wasm_scalar_output_free(&o); pipeline_free(&p); fixture_free(&f);
}
static void test_call_scratch_limit(void) {
    char directory[512]; snprintf(directory, sizeof directory, "%s/tests/conformance/p42_scalar_call_nested_overflow", SOL_TEST_SOURCE_DIR);
    Fixture f; Pipeline p; SolWasmScalarOutput o; fixture_init(&f); pipeline_init(&p); sol_wasm_scalar_output_init(&o);
    CHECK(fixture_load(&f, directory) && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY));
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits(); limits.max_scratch_bytes = 1;
    SolWasmScalarBuildRequest r = {&p.l, directory, &limits};
    CHECK(sol_wasm_scalar_build_scalar(&r, &o, &f.d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED
        && output_zero(&o));
    sol_wasm_scalar_output_free(&o); pipeline_free(&p); fixture_free(&f);
}
static bool bytes_contain(const SolWasmBackendBytes *bytes, const char *text) {
    size_t length = strlen(text);
    if (length == 0 || length > bytes->count) return false;
    for (size_t i = 0; i <= bytes->count - length; ++i)
        if (!memcmp(bytes->bytes + i, text, length)) return true;
    return false;
}
static void test_final_acceptance(void) {
    static const SolWasmScalarUsage expected = {
        4, 7, 4, 7, 13, 146, 7, 4115, 1703, 1703, 1504};
    static const unsigned char expected_sha[32] = {
        0x6a, 0x75, 0xa3, 0x62, 0x7d, 0xe5, 0x44, 0x74,
        0x18, 0x85, 0xfc, 0xd1, 0x2a, 0xad, 0x0e, 0xf2,
        0x72, 0x37, 0xe9, 0xd7, 0xd9, 0xf3, 0xc6, 0x16,
        0xf8, 0xce, 0xb1, 0x81, 0xf1, 0x15, 0xdd, 0xb4,
    };
    char directory[512]; snprintf(directory, sizeof directory,
        "%s/tests/conformance/p42_scalar_call_nested_overflow", SOL_TEST_SOURCE_DIR);
    Fixture f; Pipeline p; SolWasmScalarOutput first, output; fixture_init(&f); pipeline_init(&p);
    sol_wasm_scalar_output_init(&first); sol_wasm_scalar_output_init(&output);
    CHECK(fixture_load(&f, directory) && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY));
    SolWasmScalarBuildRequest r = {&p.l, directory, NULL};
    CHECK(sol_wasm_scalar_build_scalar(&r, &first, &f.d) == SOL_WASM_SCALAR_OK);
    SolMirLinkageDigest digest;
    CHECK(usage_equal(&first.usage, &expected)
        && sol_mir_linkage_test_sha256(first.bytes.bytes, first.bytes.count, &digest)
        && !memcmp(digest.bytes, expected_sha, sizeof expected_sha));
    Provenance records[8]; size_t record_count = 0;
    CHECK(provenance_decode(&first.bytes, records, 8, &record_count) && record_count == 7
        && !bytes_contain(&first.bytes, directory));
    SolWasmScalarLimits zero = {0}; r.limits = &zero;
    CHECK(sol_wasm_scalar_build_scalar(&r, &output, &f.d) == SOL_WASM_SCALAR_OK
        && usage_equal(&output.usage, &expected) && output.bytes.count == first.bytes.count
        && !memcmp(output.bytes.bytes, first.bytes.bytes, first.bytes.count));
    sol_wasm_scalar_output_free(&output);
#define FINAL_LIMIT(field, value) do { \
    sol_test_progress_phase("quota:" #field, "limit-check", 3); \
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits(); limits.field = (value); r.limits = &limits; \
    CHECK(sol_wasm_scalar_build_scalar(&r, &output, &f.d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&output.usage, &expected)); sol_wasm_scalar_output_free(&output); \
    sol_test_progress_completed(1); limits.field = (value) - 1; \
    CHECK(sol_wasm_scalar_build_scalar(&r, &output, &f.d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED \
        && output_zero(&output)); sol_wasm_scalar_output_free(&output); \
    sol_test_progress_completed(2); limits = sol_wasm_scalar_default_limits(); limits.field = 0; \
    CHECK(sol_wasm_scalar_build_scalar(&r, &output, &f.d) == SOL_WASM_SCALAR_INVALID_ARGUMENT \
        && output_zero(&output)); sol_wasm_scalar_output_free(&output); \
    sol_test_progress_completed(3); sol_test_progress_phase_end(); \
} while (0)
    FINAL_LIMIT(max_functions, expected.functions);
    FINAL_LIMIT(max_blocks, expected.blocks);
    FINAL_LIMIT(max_edges, expected.edges);
    FINAL_LIMIT(max_values, expected.values);
    FINAL_LIMIT(max_locals, expected.locals);
    FINAL_LIMIT(max_generated_nodes, expected.generated_nodes);
    FINAL_LIMIT(max_provenance_records, expected.provenance_records);
    FINAL_LIMIT(max_work_bytes, expected.work_bytes);
    FINAL_LIMIT(max_scratch_bytes, expected.scratch_bytes);
    FINAL_LIMIT(max_owned_bytes, expected.owned_bytes);
    FINAL_LIMIT(max_output_bytes, expected.output_bytes);
#undef FINAL_LIMIT
    sol_wasm_scalar_output_free(&first); sol_wasm_scalar_output_free(&output);
    pipeline_free(&p); fixture_free(&f);
}
static void test_allocation_sweep_fixture(const char *leaf) {
    char directory[512]; snprintf(directory, sizeof directory, "%s/tests/conformance/%s", SOL_TEST_SOURCE_DIR, leaf);
    Fixture f; Pipeline p; SolWasmScalarOutput o; fixture_init(&f); pipeline_init(&p); sol_wasm_scalar_output_init(&o);
    CHECK(fixture_load(&f, directory) && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY));
    SolWasmScalarBuildRequest r = {&p.l, directory, NULL}; size_t before = sol_wasm_scalar_test_allocation_attempts();
    CHECK(sol_wasm_scalar_build_scalar(&r, &o, &f.d) == SOL_WASM_SCALAR_OK); size_t count = sol_wasm_scalar_test_allocation_attempts() - before;
    sol_wasm_scalar_output_free(&o);
    for (size_t nth = 1; nth <= count; ++nth) {
        sol_test_progress_ordinal("scalar-allocation-ordinal", nth, count);
        size_t start = sol_wasm_scalar_test_allocation_attempts();
        sol_wasm_scalar_test_fail_allocation_after(start + nth);
        CHECK(sol_wasm_scalar_build_scalar(&r, &o, &f.d) == SOL_WASM_SCALAR_ALLOCATION_FAILED && output_zero(&o));
        sol_wasm_scalar_test_fail_allocation_after(0); sol_wasm_scalar_output_free(&o);
        sol_test_progress_phase("allocation-attempt-completed", "fault-attempt", count);
        sol_test_progress_completed(nth); sol_test_progress_phase_end();
    }
    pipeline_free(&p); fixture_free(&f);
}
static void test_allocation_sweep(void) {
    test_allocation_sweep_fixture("p42_scalar");
    test_allocation_sweep_fixture("p42_scalar_call_nested_overflow");
}
static bool invoke_two_inputs(const SolWasmBackendBytes *bytes, const char *entry) {
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine ? wasm_store_new(engine) : NULL;
    wasm_byte_vec_t input = {bytes->count, (wasm_byte_t *)bytes->bytes};
    wasm_module_t *module = store ? wasm_module_new(store, &input) : NULL;
    wasm_extern_vec_t exports = WASM_EMPTY_VEC, none = WASM_EMPTY_VEC;
    wasm_instance_t *instance = NULL;
    wasm_trap_t *trap = NULL;
    size_t function_index = SIZE_MAX;
    bool ok = module != NULL;
    if (ok) {
        wasm_importtype_vec_t imports;
        wasm_exporttype_vec_t types;
        wasm_module_imports(module, &imports);
        ok = imports.size == 0;
        wasm_importtype_vec_delete(&imports);
        wasm_module_exports(module, &types);
        for (size_t i = 0; i < types.size; ++i)
            if (name_equal(wasm_exporttype_name(types.data[i]), entry))
                function_index = i;
        ok = ok && function_index != SIZE_MAX;
        wasm_exporttype_vec_delete(&types);
    }
    if (ok) instance = wasm_instance_new(store, module, &none, &trap);
    if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
    if (ok && instance) {
        wasm_instance_exports(instance, &exports);
        wasm_func_t *function = wasm_extern_as_func(exports.data[function_index]);
        wasm_functype_t *type = function ? wasm_func_type(function) : NULL;
        const wasm_valtype_vec_t *params = type ? wasm_functype_params(type) : NULL;
        const wasm_valtype_vec_t *results = type ? wasm_functype_results(type) : NULL;
        ok = params && results && params->size == 2 && results->size == 1
            && wasm_valtype_kind(params->data[0]) == WASM_I64
            && wasm_valtype_kind(params->data[1]) == WASM_I64
            && wasm_valtype_kind(results->data[0]) == WASM_I64;
        for (size_t i = 0; ok && i < 2; ++i) {
            wasm_val_t args_data[] = {{.kind = WASM_I64, .of.i64 = i ? 4 : 125},
                {.kind = WASM_I64, .of.i64 = i ? 125 : 4}};
            wasm_val_t result_data[1];
            wasm_val_vec_t args = WASM_ARRAY_VEC(args_data);
            wasm_val_vec_t result = WASM_ARRAY_VEC(result_data);
            trap = wasm_func_call(function, &args, &result);
            if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
            else ok = result_data[0].kind == WASM_I64
                && result_data[0].of.i64 == (i ? -121 : 121);
        }
        if (type) wasm_functype_delete(type);
    } else ok = false;
    wasm_extern_vec_delete(&exports);
    if (instance) wasm_instance_delete(instance);
    if (module) wasm_module_delete(module);
    if (store) wasm_store_delete(store);
    if (engine) wasm_engine_delete(engine);
    return ok;
}

static bool invoke_checked_price(const SolWasmBackendBytes *bytes, const char *entry,
    int32_t *site_out, bool and_case, int32_t *overflow_site, int32_t *pre_site) {
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine ? wasm_store_new(engine) : NULL;
    wasm_byte_vec_t input = {bytes->count, (wasm_byte_t *)bytes->bytes};
    wasm_module_t *module = store ? wasm_module_new(store, &input) : NULL;
    wasm_extern_vec_t exports = WASM_EMPTY_VEC, none = WASM_EMPTY_VEC;
    wasm_instance_t *instance = NULL;
    wasm_trap_t *trap = NULL;
    size_t fn = SIZE_MAX, code = SIZE_MAX, site = SIZE_MAX;
    bool ok = module != NULL;
    if (ok) {
        wasm_importtype_vec_t imports;
        wasm_exporttype_vec_t types;
        wasm_module_imports(module, &imports);
        ok = imports.size == 0;
        wasm_importtype_vec_delete(&imports);
        wasm_module_exports(module, &types);
        for (size_t i = 0; i < types.size; ++i) {
            const wasm_name_t *name = wasm_exporttype_name(types.data[i]);
            if (name_equal(name, entry)) fn = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_CODE_EXPORT)) code = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_SITE_EXPORT)) site = i;
        }
        ok = ok && fn != SIZE_MAX && code != SIZE_MAX && site != SIZE_MAX;
        wasm_exporttype_vec_delete(&types);
    }
    if (ok) instance = wasm_instance_new(store, module, &none, &trap);
    if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
    if (ok && instance) {
        wasm_instance_exports(instance, &exports);
        wasm_func_t *f = wasm_extern_as_func(exports.data[fn]);
        wasm_global_t *c = wasm_extern_as_global(exports.data[code]);
        wasm_global_t *s = wasm_extern_as_global(exports.data[site]);
        ok = f && c && s;
        for (size_t i = 0; ok && i < (pre_site ? 5u : overflow_site ? 4u : 2u); ++i) {
            static const int64_t invoice_left[] = {100, 100, INT64_MIN, 500};
            static const int64_t invoice_right[] = {125, 100, 1, 125};
            static const int64_t invoice_result[] = {0, 0, 0, 375};
            static const int32_t invoice_code[] = {14, 0, 2, 0};
            static const int64_t composed_left[] = {INT64_MIN, 100, INT64_MAX, 100, 500};
            static const int64_t composed_right[] = {1, 125, -1, 100, 125};
            static const int64_t composed_result[] = {0, 0, 0, 0, 375};
            static const int32_t composed_code[] = {13, 14, 2, 0, 0};
            wasm_val_t args_data[] = {{.kind = WASM_I64,
                    .of.i64 = pre_site ? composed_left[i] : overflow_site ? invoice_left[i] : (and_case ? (i ? 500 : 100) : (i ? 125 : INT64_MIN))},
                {.kind = WASM_I64, .of.i64 = pre_site ? composed_right[i] : overflow_site ? invoice_right[i] : (and_case ? (i ? 125 : -10) : (i ? 4 : -1))}};
            wasm_val_t result_data[1], code_value, site_value;
            wasm_val_vec_t args = WASM_ARRAY_VEC(args_data), result = WASM_ARRAY_VEC(result_data);
            trap = wasm_func_call(f, &args, &result);
            if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; break; }
            wasm_global_get(c, &code_value); wasm_global_get(s, &site_value);
            ok = result_data[0].kind == WASM_I64
                && result_data[0].of.i64 == (pre_site ? composed_result[i] : overflow_site ? invoice_result[i] : (i ? (and_case ? 375 : 500) : 0))
                && code_value.kind == WASM_I32 && code_value.of.i32 == (pre_site ? composed_code[i] : overflow_site ? invoice_code[i] : (i ? 0 : 13))
                && site_value.kind == WASM_I32
                && ((pre_site ? composed_code[i] != 0 : overflow_site ? invoice_code[i] != 0 : i == 0) ? site_value.of.i32 > 0 : site_value.of.i32 == 0);
            if (pre_site && i == 0 && ok) *pre_site = site_value.of.i32;
            if ((pre_site ? i == 1 : i == 0) && ok) *site_out = site_value.of.i32;
            if (overflow_site && i == 2 && ok) *overflow_site = site_value.of.i32;
        }
    } else ok = false;
    wasm_extern_vec_delete(&exports);
    if (instance) wasm_instance_delete(instance);
    if (module) wasm_module_delete(module);
    if (store) wasm_store_delete(store);
    if (engine) wasm_engine_delete(engine);
    return ok;
}

static void test_scalar_requires(bool and_case) {
    Pipeline p; SolDiagnostics d; SolWasmScalarOutput output;
    SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
    pipeline_init(&p); sol_diagnostics_init(&d); sol_wasm_scalar_output_init(&output);
    char *directory = test_artifact_root("requires");
    char *source = directory ? joined_path(directory, "main.sol") : NULL;
    CHECK(directory && source);
    if (!directory || !source) goto done;
    FILE *file = fopen(source, "w");
    CHECK(file != NULL);
    if (!file) goto done;
    const char *text = and_case ? "module example.checked_price\n@entry\n"
        "public function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } "
        "requires { withdrawal > 0 && balance >= withdrawal } { return balance - withdrawal }\n"
        : "module example.checked_price\n@entry\n"
        "public function launch(price: Int64, quantity: Int64) -> Int64 effects { pure } "
        "requires { quantity >= 0 } { return price * quantity }\n";
    int written = fprintf(file, "%s", text);
    int closed = fclose(file);
    CHECK(written > 0 && closed == 0);
    if (written <= 0 || closed != 0) goto done;
    session = sol_compilation_create();
    CHECK(session != NULL);
    if (!session) goto done;
    CHECK(sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED);
    if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED || !validated) {
        CHECK(false); goto done;
    }
    SolEntrypointView entry;
    CHECK(sol_validated_ir_entrypoint(validated, &entry));
    if (!sol_validated_ir_entrypoint(validated, &entry)) goto done;
    bool built = pipeline_build_ir(&validated->ir, &d, &p, entry.callable, SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(built);
    if (!built) goto done;
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    SolWasmScalarResult status = sol_wasm_scalar_build_scalar(&request, &output, &d);
    CHECK(status == SOL_WASM_SCALAR_OK);
    if (status != SOL_WASM_SCALAR_OK) goto done;
    int32_t observed = 0;
    CHECK(invoke_checked_price(&output.bytes, p.n.entries[0].symbol.bytes, &observed, and_case, NULL, NULL));
    Provenance records[32]; size_t count = 0;
    CHECK(provenance_decode(&output.bytes, records, 32, &count));
    size_t matching = 0;
    for (size_t i = 0; i < p.n.failure_site_count; ++i) {
        const SolMirRuntimeFailureSite *site = &p.n.failure_sites[i];
        if (site->origin_kind != SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_RESULT) continue;
        ++matching;
        CHECK(observed > 0 && (size_t)observed <= count);
        if (observed > 0 && (size_t)observed <= count) {
            const Provenance *record = &records[(size_t)observed - 1];
            CHECK(record->tag == 3 && record->kind == site->origin_kind
                && record->start == site->source.start && record->end == site->source.end
                && record->path_length == strlen("main.sol")
                && !memcmp(record->path, "main.sol", record->path_length));
            if (and_case) {
                const char *clause = "withdrawal > 0 && balance >= withdrawal";
                const char *at = strstr(text, clause);
                CHECK(at && record->start == (size_t)(at - text)
                    && record->end == (size_t)(at - text) + strlen(clause));
            }
        }
    }
    CHECK(matching == 1);
    size_t nodes = output.usage.generated_nodes;
    size_t edges = output.usage.edges;
    if (and_case) CHECK(p.c.operations.predicate_block_count == 4
        && p.c.operations.predicate_value_count == 8 && p.c.operations.predicate_edge_count == 4
        && output.usage.blocks == p.c.materialization.block_count + 4
        && output.usage.values == p.c.materialization.value_count + 8
        && edges == p.c.materialization.edge_count + 4);
    CHECK(nodes > 1);
    sol_wasm_scalar_output_free(&output);
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits();
    request.limits = &limits; limits.max_generated_nodes = nodes;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    limits.max_generated_nodes = nodes - 1;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d)
        == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
    if (and_case) {
        sol_wasm_scalar_output_free(&output);
        limits = sol_wasm_scalar_default_limits(); limits.max_edges = edges;
        CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK);
        sol_wasm_scalar_output_free(&output);
        limits.max_edges = edges - 1;
        CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d)
            == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
    }
done:
    sol_wasm_scalar_output_free(&output); pipeline_free(&p); sol_diagnostics_free(&d);
    sol_validated_ir_free(validated); sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source); free(directory);
}

static void test_scalar_ensures(void) {
    Pipeline p; SolDiagnostics d; SolWasmScalarOutput output;
    SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
    pipeline_init(&p); sol_diagnostics_init(&d); sol_wasm_scalar_output_init(&output);
    char *directory = test_artifact_root("ensures");
    char *source = directory ? joined_path(directory, "main.sol") : NULL;
    CHECK(directory && source);
    if (!directory || !source) goto done;
    const char *text = "module example.invoice\n@entry\n"
        "public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } "
        "ensures { result >= 0 } { return subtotal - discount }\n";
    FILE *file = fopen(source, "w");
    CHECK(file != NULL);
    if (!file) goto done;
    int written = fprintf(file, "%s", text);
    int closed = fclose(file);
    CHECK(written > 0 && closed == 0);
    if (written <= 0 || closed != 0) goto done;
    session = sol_compilation_create();
    CHECK(session != NULL);
    if (!session) goto done;
    CHECK(sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED);
    if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED || !validated) {
        CHECK(false); goto done;
    }
    SolEntrypointView entry;
    CHECK(sol_validated_ir_entrypoint(validated, &entry));
    if (!sol_validated_ir_entrypoint(validated, &entry)) goto done;
    bool built = pipeline_build_ir(&validated->ir, &d, &p, entry.callable, SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(built);
    if (!built) goto done;
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    SolWasmScalarResult status = sol_wasm_scalar_build_scalar(&request, &output, &d);
    CHECK(status == SOL_WASM_SCALAR_OK);
    if (status != SOL_WASM_SCALAR_OK) goto done;
    int32_t post_site = 0, overflow_site = 0;
    CHECK(invoke_checked_price(&output.bytes, p.n.entries[0].symbol.bytes,
        &post_site, false, &overflow_site, NULL));
    CHECK(post_site > 0 && overflow_site > 0 && post_site != overflow_site);
    Provenance records[32]; size_t count = 0;
    CHECK(provenance_decode(&output.bytes, records, 32, &count));
    size_t predicate_sites = 0;
    for (size_t i = 0; i < p.n.failure_site_count; ++i) {
        const SolMirRuntimeFailureSite *site = &p.n.failure_sites[i];
        if (site->origin_kind != SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_RESULT) continue;
        ++predicate_sites;
        CHECK(post_site > 0 && (size_t)post_site <= count);
        if (post_site > 0 && (size_t)post_site <= count) {
            const Provenance *record = &records[(size_t)post_site - 1];
            const char *clause = strstr(text, "result >= 0");
            CHECK(clause && record->tag == 3 && record->kind == site->origin_kind
                && record->start == site->source.start && record->end == site->source.end
                && record->start == (size_t)(clause - text)
                && record->end == (size_t)(clause - text) + strlen("result >= 0"));
        }
    }
    CHECK(predicate_sites == 1);
    size_t instruction = 0, site = 0, record = 0;
    CHECK(failure_for_callable(&p, p.n.entries[0].callable, SOL_MIR_OPERATION_I64_SUB,
        &instruction, &site));
    CHECK(failure_record_for_site(&p, records, count, site, &record));
    CHECK(overflow_site > 0 && record + 1 == (size_t)overflow_site);
    size_t nodes = output.usage.generated_nodes;
    CHECK(nodes > 1);
    sol_wasm_scalar_output_free(&output);
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits();
    request.limits = &limits; limits.max_generated_nodes = nodes;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    limits.max_generated_nodes = nodes - 1;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d)
        == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
done:
    sol_wasm_scalar_output_free(&output); pipeline_free(&p); sol_diagnostics_free(&d);
    sol_validated_ir_free(validated); sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source); free(directory);
}

typedef struct {
    int64_t left, right, value;
    int32_t code;
} ScalarPairCase;

static bool invoke_pair_matrix(const SolWasmBackendBytes *bytes, const char *entry,
    const ScalarPairCase *cases, size_t count, int32_t *sites) {
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine ? wasm_store_new(engine) : NULL;
    wasm_byte_vec_t input = {bytes->count, (wasm_byte_t *)bytes->bytes};
    wasm_module_t *module = store ? wasm_module_new(store, &input) : NULL;
    wasm_extern_vec_t exports = WASM_EMPTY_VEC, none = WASM_EMPTY_VEC;
    wasm_instance_t *instance = NULL; wasm_trap_t *trap = NULL;
    size_t fn = SIZE_MAX, code = SIZE_MAX, site = SIZE_MAX;
    bool ok = module != NULL;
    if (ok) {
        wasm_importtype_vec_t imports; wasm_exporttype_vec_t types;
        wasm_module_imports(module, &imports);
        ok = imports.size == 0;
        wasm_importtype_vec_delete(&imports);
        wasm_module_exports(module, &types);
        for (size_t i = 0; i < types.size; ++i) {
            const wasm_name_t *name = wasm_exporttype_name(types.data[i]);
            if (name_equal(name, entry)) fn = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_CODE_EXPORT)) code = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_SITE_EXPORT)) site = i;
        }
        ok = ok && types.size == 3 && fn != SIZE_MAX && code != SIZE_MAX && site != SIZE_MAX;
        wasm_exporttype_vec_delete(&types);
    }
    if (ok) instance = wasm_instance_new(store, module, &none, &trap);
    if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
    if (ok && instance) {
        wasm_instance_exports(instance, &exports);
        wasm_func_t *f = wasm_extern_as_func(exports.data[fn]);
        wasm_global_t *c = wasm_extern_as_global(exports.data[code]);
        wasm_global_t *s = wasm_extern_as_global(exports.data[site]);
        ok = f && c && s;
        for (size_t i = 0; ok && i < count; ++i) {
            wasm_val_t args_data[] = {{.kind = WASM_I64, .of.i64 = cases[i].left},
                {.kind = WASM_I64, .of.i64 = cases[i].right}};
            wasm_val_t result_data[1], cv, sv;
            wasm_val_vec_t args = WASM_ARRAY_VEC(args_data), result = WASM_ARRAY_VEC(result_data);
            trap = wasm_func_call(f, &args, &result);
            if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; break; }
            wasm_global_get(c, &cv); wasm_global_get(s, &sv);
            ok = result_data[0].kind == WASM_I64 && result_data[0].of.i64 == cases[i].value
                && cv.kind == WASM_I32 && cv.of.i32 == cases[i].code && sv.kind == WASM_I32
                && (cases[i].code ? sv.of.i32 > 0 : sv.of.i32 == 0);
            if (ok) sites[i] = sv.of.i32;
        }
    } else ok = false;
    wasm_extern_vec_delete(&exports);
    if (instance) wasm_instance_delete(instance);
    if (module) wasm_module_delete(module);
    if (store) wasm_store_delete(store);
    if (engine) wasm_engine_delete(engine);
    return ok;
}

static bool invoke_old(const SolWasmBackendBytes *bytes, const char *entry,
    bool pair, int32_t *pre_site, int32_t *post_site, int32_t *addition_site) {
    static const ScalarPairCase single[] = {{500, -25, 0, 14}, {500, 0, 500, 0},
        {INT64_MAX, 1, 0, 2}, {500, 125, 625, 0}};
    static const ScalarPairCase both[] = {{INT64_MIN, -1, 0, 13}, {500, -25, 0, 14},
        {INT64_MAX, 1, 0, 2}, {500, 125, 625, 0}};
    int32_t sites[4] = {0};
    if (!invoke_pair_matrix(bytes, entry, pair ? both : single, 4, sites)) return false;
    *pre_site = pair ? sites[0] : 0;
    *post_site = sites[pair ? 1 : 0];
    *addition_site = sites[2];
    return *post_site != *addition_site
        && (!pair || (*pre_site != *post_site && *pre_site != *addition_site));
}

static bool invoke_guard(const SolWasmBackendBytes *bytes, const char *entry, int32_t *site_out) {
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine ? wasm_store_new(engine) : NULL;
    wasm_byte_vec_t input = {bytes->count, (wasm_byte_t *)bytes->bytes};
    wasm_module_t *module = store ? wasm_module_new(store, &input) : NULL;
    wasm_extern_vec_t exports = WASM_EMPTY_VEC, none = WASM_EMPTY_VEC;
    wasm_instance_t *instance = NULL; wasm_trap_t *trap = NULL;
    size_t fn = SIZE_MAX, code = SIZE_MAX, site = SIZE_MAX;
    bool ok = module != NULL;
    if (ok) {
        wasm_importtype_vec_t imports; wasm_exporttype_vec_t types;
        wasm_module_imports(module, &imports);
        ok = imports.size == 0; wasm_importtype_vec_delete(&imports);
        wasm_module_exports(module, &types);
        for (size_t i = 0; i < types.size; ++i) {
            const wasm_name_t *name = wasm_exporttype_name(types.data[i]);
            if (name_equal(name, entry)) fn = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_CODE_EXPORT)) code = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_SITE_EXPORT)) site = i;
        }
        ok = ok && fn != SIZE_MAX && code != SIZE_MAX && site != SIZE_MAX;
        wasm_exporttype_vec_delete(&types);
    }
    if (ok) instance = wasm_instance_new(store, module, &none, &trap);
    if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
    if (ok && instance) {
        wasm_instance_exports(instance, &exports);
        wasm_func_t *f = wasm_extern_as_func(exports.data[fn]);
        wasm_global_t *c = wasm_extern_as_global(exports.data[code]);
        wasm_global_t *s = wasm_extern_as_global(exports.data[site]);
        static const int64_t units[] = {0, -1, 4}, values[] = {0, 0, 250};
        static const int32_t codes[] = {12, 12, 0};
        ok = f && c && s;
        for (size_t i = 0; ok && i < 3; ++i) {
            wasm_val_t args_data[] = {{.kind = WASM_I64, .of.i64 = 1000},
                {.kind = WASM_I64, .of.i64 = units[i]}};
            wasm_val_t result_data[1], cv, sv;
            wasm_val_vec_t args = WASM_ARRAY_VEC(args_data), result = WASM_ARRAY_VEC(result_data);
            trap = wasm_func_call(f, &args, &result);
            if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; break; }
            wasm_global_get(c, &cv); wasm_global_get(s, &sv);
            ok = result_data[0].kind == WASM_I64 && result_data[0].of.i64 == values[i]
                && cv.kind == WASM_I32 && cv.of.i32 == codes[i] && sv.kind == WASM_I32
                && (codes[i] ? sv.of.i32 > 0 : sv.of.i32 == 0);
            if (ok && i == 0) *site_out = sv.of.i32;
            if (ok && i == 1) ok = sv.of.i32 == *site_out;
        }
    } else ok = false;
    wasm_extern_vec_delete(&exports);
    if (instance) wasm_instance_delete(instance);
    if (module) wasm_module_delete(module);
    if (store) wasm_store_delete(store);
    if (engine) wasm_engine_delete(engine);
    return ok;
}

static void test_scalar_guard(bool negative) {
    Pipeline p; SolDiagnostics d; SolWasmScalarOutput output;
    SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
    pipeline_init(&p); sol_diagnostics_init(&d); sol_wasm_scalar_output_init(&output);
    char *directory = test_artifact_root("guard");
    char *source = directory ? joined_path(directory, "main.sol") : NULL;
    CHECK(directory && source);
    if (!directory || !source) goto done;
    const char *text = negative
        ? "module example.unit_price_guard\n@entry\npublic function launch(total: Int64, units: Int64) -> Int64 effects { pure } { unreachable because { true } }\n"
        : "module example.unit_price_guard\n@entry\npublic function launch(total: Int64, units: Int64) -> Int64 effects { pure } { require units > 0 else { unreachable because { true } } return total / units }\n";
    FILE *file = fopen(source, "w");
    CHECK(file != NULL);
    if (!file) goto done;
    int written = fprintf(file, "%s", text), closed = fclose(file);
    CHECK(written > 0 && closed == 0);
    if (written <= 0 || closed != 0) goto done;
    session = sol_compilation_create();
    CHECK(session != NULL);
    if (!session) goto done;
    CHECK(sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED);
    if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED || !validated) {
        CHECK(false); goto done;
    }
    SolEntrypointView entry;
    CHECK(sol_validated_ir_entrypoint(validated, &entry));
    if (!sol_validated_ir_entrypoint(validated, &entry)) goto done;
    bool built = pipeline_build_ir(&validated->ir, &d, &p, entry.callable, SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(built);
    if (!built) goto done;
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    SolWasmScalarResult status = sol_wasm_scalar_build_scalar(&request, &output, &d);
    if (negative) {
        CHECK(status == SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE && output_zero(&output));
        goto done;
    }
    const SolMirMaterialization *m = &p.c.materialization;
    CHECK(m->image_count == 1 && m->block_count == 3);
    if (m->image_count != 1) goto done;
    size_t block = m->images[0].entry;
    if (block >= m->block_count) { CHECK(false); goto done; }
    const SolMirMaterializedTerminator *branch = &m->blocks[block].terminator;
    CHECK(branch->kind == SOL_MIR_TERM_BRANCH && branch->false_edge < m->edge_count);
    if (branch->false_edge >= m->edge_count) goto done;
    size_t failed = m->edges[branch->false_edge].block;
    CHECK(failed < m->block_count && failed < p.l.image_terminator_count);
    if (failed >= m->block_count || failed >= p.l.image_terminator_count) goto done;
    const SolMirMaterializedTerminator *terminal = &m->blocks[failed].terminator;
    const SolMirRuntimeLoweredImageTerminator *row = &p.l.image_terminators[failed];
    CHECK(terminal->kind == SOL_MIR_TERM_UNREACHABLE && p.l.image_blocks[failed].incoming_edges.count == 1
        && branch->false_edge < p.l.image_edge_count
        && p.l.image_edges[branch->false_edge].source == block
        && p.l.image_edges[branch->false_edge].target == failed
        && terminal->source_statement < validated->ir.statement_count
        && terminal->obligation_ordinal < validated->ir.unreachable_obligation_count
        && row->cleanup_event < p.q.event_count && row->failure_site < p.n.failure_site_count);
    if (row->cleanup_event >= p.q.event_count || row->failure_site >= p.n.failure_site_count) goto done;
    const SolMirRuntimeCleanupEvent *event = &p.q.events[row->cleanup_event];
    CHECK(event->producer == SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_UNREACHABLE
        && event->owner == 0 && event->block == failed
        && event->inherited_failure_site == row->failure_site
        && event->transitions.count == 1 && event->transitions.offset < p.q.transition_count);
    if (event->transitions.count != 1 || event->transitions.offset >= p.q.transition_count) goto done;
    const SolMirRuntimeCleanupTransition *transition = &p.q.transitions[event->transitions.offset];
    CHECK(transition->event == row->cleanup_event
        && transition->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE
        && transition->failure_source == SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_INHERITED_P31
        && transition->failure_site == row->failure_site && transition->actions.count > 0);
    if (transition->actions.count && transition->actions.offset + transition->actions.count <= p.q.action_count) {
        const SolMirRuntimeCleanupAction *last = &p.q.actions[transition->actions.offset + transition->actions.count - 1];
        CHECK(last->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE
            && last->flags == SOL_MIR_RUNTIME_CLEANUP_ACTION_FAILURE_ONLY
            && last->target == row->failure_site);
    }
    CHECK(status == SOL_WASM_SCALAR_OK);
    if (status != SOL_WASM_SCALAR_OK) goto done;
    int32_t observed = 0;
    CHECK(invoke_guard(&output.bytes, p.n.entries[0].symbol.bytes, &observed));
    Provenance records[32]; size_t count = 0, terminal_record = 0, division_record = 0;
    CHECK(provenance_decode(&output.bytes, records, 32, &count));
    CHECK(failure_record_for_site(&p, records, count, row->failure_site, &terminal_record));
    const char *unreachable = strstr(text, "unreachable because { true }");
    CHECK(observed > 0 && (size_t)observed == terminal_record + 1);
    if (terminal_record < count) CHECK(unreachable
        && records[terminal_record].kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_UNREACHABLE
        && records[terminal_record].start == (size_t)(unreachable - text)
        && records[terminal_record].end == (size_t)(unreachable - text) + strlen("unreachable because { true }"));
    size_t instruction = 0, division_site = 0;
    CHECK(failure_for_callable(&p, p.n.entries[0].callable, SOL_MIR_OPERATION_I64_DIV,
        &instruction, &division_site));
    CHECK(failure_record_for_site(&p, records, count, division_site, &division_record));
    const char *division = strstr(text, "total / units");
    if (division_record < count) CHECK(division && division_record != terminal_record
        && records[division_record].kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_ARITHMETIC
        && records[division_record].start == (size_t)(division - text)
        && records[division_record].end == (size_t)(division - text) + strlen("total / units"));
done:
    sol_wasm_scalar_output_free(&output); pipeline_free(&p); sol_diagnostics_free(&d);
    sol_validated_ir_free(validated); sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source); free(directory);
}

static bool invoke_literal_panic(const SolWasmBackendBytes *bytes, const char *entry,
    const uint8_t *message, size_t length, int32_t expected_site,
    size_t arity, bool bare) {
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine ? wasm_store_new(engine) : NULL;
    wasm_byte_vec_t input = {bytes->count, (wasm_byte_t *)bytes->bytes};
    wasm_module_t *module = store ? wasm_module_new(store, &input) : NULL;
    wasm_instance_t *instance = NULL; wasm_trap_t *trap = NULL;
    wasm_extern_vec_t exports = WASM_EMPTY_VEC, none = WASM_EMPTY_VEC;
    size_t fn = SIZE_MAX, code = SIZE_MAX, site = SIZE_MAX, offset = SIZE_MAX;
    size_t count = SIZE_MAX, memory = SIZE_MAX;
    bool ok = module != NULL;
    if (ok) {
        wasm_importtype_vec_t imports; wasm_exporttype_vec_t types;
        wasm_module_imports(module, &imports);
        ok = imports.size == 0; wasm_importtype_vec_delete(&imports);
        wasm_module_exports(module, &types);
        ok = ok && types.size == 6;
        for (size_t i = 0; i < types.size; ++i) {
            const wasm_name_t *name = wasm_exporttype_name(types.data[i]);
            const wasm_externtype_t *type = wasm_exporttype_type(types.data[i]);
            if (name_equal(name, entry) && wasm_externtype_kind(type) == WASM_EXTERN_FUNC) fn = i;
            else if (name_equal(name, "sol.memory.v1") && wasm_externtype_kind(type) == WASM_EXTERN_MEMORY) {
                const wasm_memorytype_t *mt = wasm_externtype_as_memorytype_const(type);
                const wasm_limits_t *limits = mt ? wasm_memorytype_limits(mt) : NULL;
                if (limits && limits->min == 1 && limits->max == 1) memory = i;
            } else if (wasm_externtype_kind(type) == WASM_EXTERN_GLOBAL) {
                const wasm_globaltype_t *gt = wasm_externtype_as_globaltype_const(type);
                if (!gt || wasm_valtype_kind(wasm_globaltype_content(gt)) != WASM_I32) { ok = false; continue; }
                if (name_equal(name, SOL_WASM_SCALAR_FAILURE_CODE_EXPORT)
                    && wasm_globaltype_mutability(gt) == WASM_VAR) code = i;
                else if (name_equal(name, SOL_WASM_SCALAR_FAILURE_SITE_EXPORT)
                    && wasm_globaltype_mutability(gt) == WASM_VAR) site = i;
                else if (name_equal(name, "sol.p44.panic_detail_offset.unstable")
                    && wasm_globaltype_mutability(gt) == WASM_CONST) offset = i;
                else if (name_equal(name, "sol.p44.panic_detail_length.unstable")
                    && wasm_globaltype_mutability(gt) == WASM_VAR) count = i;
                else ok = false;
            } else ok = false;
        }
        ok = ok && fn != SIZE_MAX && code != SIZE_MAX && site != SIZE_MAX
            && offset != SIZE_MAX && count != SIZE_MAX && memory != SIZE_MAX;
        wasm_exporttype_vec_delete(&types);
    }
    if (ok) instance = wasm_instance_new(store, module, &none, &trap);
    if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
    if (ok && instance) {
        wasm_instance_exports(instance, &exports);
        wasm_func_t *f = wasm_extern_as_func(exports.data[fn]);
        wasm_global_t *c = wasm_extern_as_global(exports.data[code]);
        wasm_global_t *s = wasm_extern_as_global(exports.data[site]);
        wasm_global_t *d = wasm_extern_as_global(exports.data[offset]);
        wasm_global_t *n = wasm_extern_as_global(exports.data[count]);
        wasm_memory_t *mem = wasm_extern_as_memory(exports.data[memory]);
        wasm_functype_t *ft = f ? wasm_func_type(f) : NULL;
        const wasm_valtype_vec_t *ps = ft ? wasm_functype_params(ft) : NULL;
        const wasm_valtype_vec_t *rs = ft ? wasm_functype_results(ft) : NULL;
        wasm_val_t cv, sv, dv, nv;
        ok = f && c && s && d && n && mem && ps && rs && ps->size == arity && rs->size == 1
            && (arity == 0 || (arity == 2 && wasm_valtype_kind(ps->data[0]) == WASM_I64
                && wasm_valtype_kind(ps->data[1]) == WASM_I64))
            && wasm_valtype_kind(rs->data[0]) == WASM_I64 && wasm_memory_data_size(mem) == 65536;
        if (ok) {
            wasm_global_get(c, &cv); wasm_global_get(s, &sv); wasm_global_get(d, &dv); wasm_global_get(n, &nv);
            ok = cv.of.i32 == 0 && sv.of.i32 == 0 && nv.of.i32 == 0
                && dv.of.i32 == (int32_t)(9 + length) && length <= 191
                && (size_t)dv.of.i32 <= 65536 - 192;
        }
        const uint8_t *data = ok ? (const uint8_t *)wasm_memory_data(mem) : NULL;
        if (ok) {
            for (size_t at = 8; at <= (size_t)dv.of.i32; ++at)
                if (data[at] != 0) ok = false;
        }
        const int64_t first[] = {1000, 1000, INT64_MIN, 1000};
        const int64_t second[] = {0, 4, -1, 4};
        for (size_t i = 0; ok && i < 4; ++i) {
            wasm_val_t args_data[] = {{.kind = WASM_I64, .of.i64 = first[i]},
                {.kind = WASM_I64, .of.i64 = second[i]}}, result_data[1];
            wasm_val_vec_t args = arity ? (wasm_val_vec_t)WASM_ARRAY_VEC(args_data)
                : (wasm_val_vec_t)WASM_EMPTY_VEC;
            wasm_val_vec_t result = WASM_ARRAY_VEC(result_data);
            trap = wasm_func_call(f, &args, &result);
            if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; break; }
            wasm_global_get(c, &cv); wasm_global_get(s, &sv); wasm_global_get(n, &nv);
            bool failed = bare || i % 2 == 0;
            ok = result_data[0].kind == WASM_I64 && result_data[0].of.i64 == (failed ? 0 : 250)
                && cv.of.i32 == (failed ? 1 : 0) && sv.of.i32 == (failed ? expected_site : 0)
                && nv.of.i32 == (failed ? (int32_t)length : 0)
                && (!failed || !memcmp(data + dv.of.i32, message, length))
                && data[(size_t)dv.of.i32 + (failed ? length : 0)] == 0;
        }
        if (ft) wasm_functype_delete(ft);
    } else ok = false;
    wasm_extern_vec_delete(&exports);
    if (instance) wasm_instance_delete(instance);
    if (module) wasm_module_delete(module);
    if (store) wasm_store_delete(store);
    if (engine) wasm_engine_delete(engine);
    return ok;
}

static SolMirCalleeStatus helper_panic_provider(void *context, SolIrCallableId callable,
    const SolMir **mir) {
    const Pipeline *p = context;
    *mir = NULL;
    for (size_t i = 0; i < p->c.program.template_count; ++i)
        if (p->c.program.templates[i].callable == callable) {
            if (*mir) return SOL_MIR_CALLEE_UNAVAILABLE;
            *mir = &p->c.program.templates[i].mir;
        }
    return *mir ? SOL_MIR_CALLEE_FOUND : SOL_MIR_CALLEE_UNAVAILABLE;
}

static bool helper_replace(char *out, size_t capacity, const char *text,
    const char *needle, const char *replacement) {
    const char *at = strstr(text, needle);
    if (!at || strstr(at + strlen(needle), needle)) return false;
    int n = snprintf(out, capacity, "%.*s%s%s", (int)(at - text), text,
        replacement, at + strlen(needle));
    return n >= 0 && (size_t)n < capacity;
}

static void helper_panic_variants(const char *text) {
    const char *needles[] = {
        "return unit_price(total, units)",
        "    return unit_price(total, units)",
        "effects { panic } {\n    return unit_price(total, units)",
        "@entry\n",
        "units must be positive"
    };
    char long_text[193];
    memset(long_text, 'a', 190); memcpy(long_text + 190, "\xc3\xa9", 3);
    const char *replacements[] = {
        "return unit_price(units, total)",
        "    if units > 0 { return unit_price(total, units) } else { return 0 }",
        "effects { panic } requires { total >= 0 } {\n    return unit_price(total, units)",
        "function relay(total: Int64, units: Int64) -> Int64 effects { panic } { return unit_price(total, units) }\n\n@entry\n",
        long_text
    };
    for (size_t which = 0; which < 5; ++which) {
        char changed[2048], complete[2048];
        bool replaced = helper_replace(changed, sizeof changed, text, needles[which], replacements[which]);
        if (which == 3 && replaced)
            replaced = helper_replace(complete, sizeof complete, changed,
                "    return unit_price(total, units)\n", "    return relay(total, units)\n");
        else if (replaced) (void)snprintf(complete, sizeof complete, "%s", changed);
        CHECK(replaced);
        if (!replaced) continue;
        Pipeline p; SolDiagnostics d; SolWasmScalarOutput output;
        SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
        pipeline_init(&p); sol_diagnostics_init(&d); sol_wasm_scalar_output_init(&output);
        char *directory = test_artifact_root("helper-panic-variant");
        char *source = directory ? joined_path(directory, "main.sol") : NULL;
        CHECK(directory && source);
        if (!directory || !source) goto done_negative;
        FILE *file = fopen(source, "wb"); CHECK(file != NULL);
        if (!file) goto done_negative;
        size_t length = strlen(complete), written = fwrite(complete, 1, length, file);
        int closed = fclose(file); CHECK(written == length && closed == 0);
        if (written != length || closed) goto done_negative;
        session = sol_compilation_create(); CHECK(session != NULL);
        if (!session) goto done_negative;
        CHECK(sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED);
        if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED || !validated) {
            CHECK(false); goto done_negative;
        }
        SolEntrypointView entry;
        if (!sol_validated_ir_entrypoint(validated, &entry)
            || !pipeline_build_ir(&validated->ir, &d, &p, entry.callable, SOL_MIR_PROGRAM_ROOT_ENTRY)) {
            CHECK(false); goto done_negative;
        }
        SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
        SolWasmScalarResult status = sol_wasm_scalar_build_scalar(&request, &output, &d);
        if (which == 2 || which == 4)
            CHECK(status == SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE && output_zero(&output));
        else
            CHECK(status == SOL_WASM_SCALAR_OK && output.bytes.count != 0);
        printf("I C variant=%zu outcome=%d bytes=%zu\n", which, status, output.bytes.count);
done_negative:
        sol_wasm_scalar_output_free(&output); pipeline_free(&p); sol_diagnostics_free(&d);
        sol_validated_ir_free(validated); sol_compilation_free(session);
        if (source) (void)unlink(source);
        if (directory) (void)rmdir(directory);
        free(source); free(directory);
    }
}

static void test_scalar_helper_panic(void) {
    static const char text[] =
        "module example.unit_price_helper_panic\n\n"
        "function unit_price(total: Int64, units: Int64) -> Int64 effects { panic } {\n"
        "    require units > 0 else { panic \"units must be positive\" }\n"
        "    return total / units\n}\n\n@entry\n"
        "public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {\n"
        "    return unit_price(total, units)\n}\n";
    static const uint8_t source_sha[] = {
        0x3f,0xb1,0x55,0x84,0x50,0xbe,0xa5,0x0b,0x71,0x0e,0xef,0xca,0x22,0x36,0x03,0x14,
        0x95,0x41,0x20,0xca,0x2e,0xc0,0x35,0xbb,0xf4,0x13,0xcf,0xc2,0x32,0xe1,0x6c,0x7c};
    static const uint8_t wasm_sha[] = {
        0xfa,0x5d,0x95,0x80,0xa1,0x35,0xa6,0x77,0xc7,0xcb,0x31,0x0d,0x4d,0xeb,0x35,0x5c,
        0xaa,0xa4,0xbf,0x34,0x11,0x77,0x83,0xf2,0x3f,0xfb,0x33,0x47,0xf3,0x92,0x6e,0xc9};
    Pipeline p; SolDiagnostics d; SolWasmScalarOutput output, baseline;
    SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
    pipeline_init(&p); sol_diagnostics_init(&d);
    sol_wasm_scalar_output_init(&output); sol_wasm_scalar_output_init(&baseline);
    bool parent = test_artifact_parent();
    CHECK(parent);
    if (!parent) goto done_helper_panic_no_directory;
    char *directory = test_artifact_root("helper-panic");
    char *source = directory ? joined_path(directory, "main.sol") : NULL;
    CHECK(directory && source);
    if (!directory || !source) goto done_helper_panic;
    FILE *file = fopen(source, "wb"); CHECK(file != NULL);
    if (!file) goto done_helper_panic;
    size_t written = fwrite(text, 1, sizeof text - 1, file);
    int closed = fclose(file); CHECK(written == sizeof text - 1 && closed == 0);
    if (written != sizeof text - 1 || closed) goto done_helper_panic;
    session = sol_compilation_create(); CHECK(session != NULL);
    if (!session) goto done_helper_panic;
    CHECK(sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED);
    if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED || !validated) {
        CHECK(false); goto done_helper_panic;
    }
    SolEntrypointView entry;
    if (!sol_validated_ir_entrypoint(validated, &entry)
        || !pipeline_build_ir(&validated->ir, &d, &p, entry.callable, SOL_MIR_PROGRAM_ROOT_ENTRY)) {
        CHECK(false); goto done_helper_panic;
    }
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    if (sol_wasm_scalar_build_scalar(&request, &baseline, &d) != SOL_WASM_SCALAR_OK) {
        CHECK(false); goto done_helper_panic;
    }
    SolMirLinkageDigest digest;
    CHECK(sol_mir_linkage_test_sha256(text, sizeof text - 1, &digest)
        && !memcmp(digest.bytes, source_sha, sizeof source_sha));
    CHECK(sol_mir_linkage_test_sha256(baseline.bytes.bytes, baseline.bytes.count, &digest)
        && !memcmp(digest.bytes, wasm_sha, sizeof wasm_sha));
    CHECK(p.c.materialization.image_count == 2 && p.n.call_count == 1
        && baseline.usage.functions == 3 && baseline.usage.blocks == 6 && baseline.usage.edges == 4);
    const SolMirRuntimeCall *call = &p.n.calls[0];
    const SolMirMaterialization *m = &p.c.materialization;
    size_t resume_block = m->edges[call->failure_edge].block;
    size_t invoke_event = p.l.image_terminators[call->block].cleanup_event;
    size_t resume_event = p.l.image_terminators[resume_block].cleanup_event;
    size_t panic_block = SIZE_MAX, literal_instruction = SIZE_MAX;
    for (size_t i = 0; i < m->block_count; ++i)
        if (m->blocks[i].terminator.kind == SOL_MIR_TERM_PANIC) panic_block = i;
    for (size_t i = 0; i < m->instruction_count; ++i)
        if (m->instructions[i].kind == SOL_MIR_INST_CONST_TEXT) literal_instruction = i;
    CHECK(panic_block != SIZE_MAX && literal_instruction != SIZE_MAX);
    if (panic_block != SIZE_MAX && literal_instruction != SIZE_MAX) {
        size_t panic_event = p.l.image_terminators[panic_block].cleanup_event;
        size_t allocation_event = p.l.image_instructions[literal_instruction].cleanup_event;
        CHECK(invoke_event < p.q.event_count && resume_event < p.q.event_count
            && panic_event < p.q.event_count && allocation_event < p.q.event_count);
        printf("I joins literal=%zu allocation-event=%zu supplemental=%zu panic-block=%zu panic-event=%zu site=%zu invoke-event=%zu call-site=%zu resume-block=%zu resume-event=%zu\n",
            literal_instruction, allocation_event, p.q.events[allocation_event].supplemental_site,
            panic_block, panic_event, p.l.image_terminators[panic_block].failure_site,
            invoke_event, call->failure_site, resume_block, resume_event);
        size_t ids[] = {allocation_event, panic_event, invoke_event, resume_event};
        for (size_t i = 0; i < 4; ++i) {
            const SolMirRuntimeCleanupEvent *event = &p.q.events[ids[i]];
            for (size_t j = 0; j < event->transitions.count; ++j) {
                const SolMirRuntimeCleanupTransition *t = &p.q.transitions[event->transitions.offset + j];
                printf("I transition=%zu event=%zu role=%d source=%d site=%zu mask=%u actions=%zu+%zu\n",
                    event->transitions.offset + j, ids[i], (int)t->edge_role, (int)t->failure_source,
                    t->failure_site, t->failure_mask, t->actions.offset, t->actions.count);
                for (size_t k = 0; k < t->actions.count; ++k) {
                    const SolMirRuntimeCleanupAction *a = &p.q.actions[t->actions.offset + k];
                    printf("I action=%zu kind=%d flags=%u target=%zu recipe=%zu drop-path=%zu\n",
                        t->actions.offset + k, (int)a->kind, a->flags, a->target,
                        (size_t)a->recipe, a->drop_path);
                }
            }
        }
    }
    size_t panic_site = SIZE_MAX, division_instruction = 0, division_site = 0;
    for (size_t i = 0; i < p.n.failure_site_count; ++i)
        if (p.n.failure_sites[i].origin_kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_PANIC) {
            CHECK(panic_site == SIZE_MAX); panic_site = i;
        }
    size_t helper = p.n.calls[0].internal;
    Provenance records[32]; size_t count = 0, panic_record = 0, division_record = 0, call_record = 0;
    bool found = provenance_decode(&baseline.bytes, records, 32, &count)
        && failure_record_for_site(&p, records, count, panic_site, &panic_record)
        && failure_for_callable(&p, helper, SOL_MIR_OPERATION_I64_DIV, &division_instruction, &division_site)
        && failure_record_for_site(&p, records, count, division_site, &division_record)
        && failure_record_for_site(&p, records, count, p.n.calls[0].failure_site, &call_record);
    CHECK(found && panic_record != division_record && panic_record != call_record
        && division_record != call_record);
    const char *panic_text = strstr(text, "panic \"units must be positive\"");
    if (found) {
        const char *divide = strstr(text, "total / units");
        const char *invoke = strstr(text, "unit_price(total, units)");
        CHECK(panic_record + 1 == 4 && records[panic_record].start == (size_t)(panic_text - text)
            && records[panic_record].end == (size_t)(panic_text - text) + strlen("panic \"units must be positive\""));
        CHECK(divide && invoke && records[division_record].start == (size_t)(divide - text)
            && records[division_record].end == (size_t)(divide - text) + strlen("total / units")
            && records[call_record].start == (size_t)(invoke - text)
            && records[call_record].end == (size_t)(invoke - text) + strlen("unit_price(total, units)"));
        CHECK(invoke_literal_panic(&baseline.bytes, p.n.entries[0].symbol.bytes,
            (const uint8_t *)"units must be positive", 22, (int32_t)(panic_record + 1), 2, false));
        printf("I panic=%zu division=%zu call=%zu\n", panic_record + 1, division_record + 1, call_record + 1);
    }
    const SolMir *mir = NULL;
    CHECK(helper_panic_provider(&p, entry.callable, &mir) == SOL_MIR_CALLEE_FOUND && mir);
    if (mir) {
        SolInterpreterValue args[] = {{.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = 1000},
            {.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = 0}};
        SolMirEvaluateRequest mr = {.ir = &validated->ir, .entry = mir, .arguments = args,
            .argument_count = 2, .callee_provider = helper_panic_provider, .callee_context = &p};
        SolMirEvaluateResult result; sol_mir_evaluate_result_init(&result);
        bool ok = sol_mir_evaluate(&mr, &result);
        printf("I MIR result=%d code=%d message=%s\n", ok, (int)result.diagnostic.code, result.diagnostic.message);
        CHECK(!ok && result.diagnostic.code == SOL_INTERPRETER_PANIC
            && !strcmp(result.diagnostic.message, "units must be positive")
            && !strcmp(result.diagnostic.file, source)
            && result.diagnostic.file_offset == (size_t)(panic_text - text)
            && result.diagnostic.span.start == validated->ir.files[0].aggregate_start + (size_t)(panic_text - text)
            && result.diagnostic.span.end - result.diagnostic.span.start == strlen("panic \"units must be positive\""));
        sol_mir_evaluate_result_free(&result);
        args[1].as.integer = 4; sol_mir_evaluate_result_init(&result);
        CHECK(sol_mir_evaluate(&mr, &result) && result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == 250);
        sol_mir_evaluate_result_free(&result);
    }
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK
        && output.bytes.count == baseline.bytes.count
        && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count));
    SolWasmScalarLimits limits;
    request.limits = &limits;
#define I_LIMIT(field, measure) do { \
    size_t exact = (measure); limits = sol_wasm_scalar_default_limits(); limits.field = exact; \
    CHECK(exact > 1 && sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK \
        && output.bytes.count == baseline.bytes.count \
        && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count) \
        && !memcmp(&output.usage, &baseline.usage, sizeof output.usage)); \
    limits.field = exact - 1; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED \
        && output_zero(&output)); \
    limits.field = exact; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK \
        && output.bytes.count == baseline.bytes.count \
        && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count) \
        && !memcmp(&output.usage, &baseline.usage, sizeof output.usage)); \
    printf("I " #field " exact=%zu below=%zu recovered\n", exact, exact - 1); \
} while (0)
    I_LIMIT(max_work_bytes, baseline.usage.work_bytes);
    I_LIMIT(max_scratch_bytes, baseline.usage.scratch_bytes);
    I_LIMIT(max_owned_bytes, baseline.usage.owned_bytes);
    I_LIMIT(max_generated_nodes, baseline.usage.generated_nodes);
    I_LIMIT(max_output_bytes, baseline.usage.output_bytes);
#undef I_LIMIT
    request.limits = NULL;
    for (size_t fail = 1; fail <= 3; ++fail) {
        size_t attempts = sol_wasm_scalar_test_allocation_attempts();
        sol_wasm_scalar_test_fail_allocation_after(attempts + fail);
        CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_ALLOCATION_FAILED
            && output_zero(&output));
        sol_wasm_scalar_test_fail_allocation_after(0);
        CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK
            && output.bytes.count == baseline.bytes.count
            && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count)
            && usage_equal(&output.usage, &baseline.usage));
    }
    printf("I site index and call catalog allocation faults cleared and recovered\n");
    helper_panic_variants(text);
done_helper_panic:
    sol_wasm_scalar_output_free(&output); sol_wasm_scalar_output_free(&baseline);
    pipeline_free(&p); sol_diagnostics_free(&d);
    sol_validated_ir_free(validated); sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source); free(directory);
    return;
done_helper_panic_no_directory:
    sol_wasm_scalar_output_free(&output); sol_wasm_scalar_output_free(&baseline);
    pipeline_free(&p); sol_diagnostics_free(&d);
}

static void test_scalar_panic_literals(void) {
    static const char head[] = "module example.unit_price_panic\n\n@entry\n"
        "public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {\n";
    static const char tail[] = "    return total / units\n}\n";
    static const uint8_t baseline_message[] = "units must be positive";
    static const uint8_t escaped_message[] = "\n\t\"\\";
    char long191[192], long192[193], escaped_source[512], text[1024];
    bool parent = test_artifact_parent();
    CHECK(parent);
    if (!parent) return;
    memset(long191, 'a', 189); memcpy(long191 + 189, "\xc3\xa9", 3);
    memset(long192, 'a', 190); memcpy(long192 + 190, "\xc3\xa9", 3);
    SolWasmScalarOutput output;
    sol_wasm_scalar_output_init(&output);
    for (size_t which = 0; which < 8; ++which) {
        Pipeline p; SolDiagnostics d; SolWasmScalarOutput baseline;
        SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
        pipeline_init(&p); sol_diagnostics_init(&d);
        sol_wasm_scalar_output_init(&baseline);
        char *directory = test_artifact_root("literal-panic");
        char *source = directory ? joined_path(directory, "main.sol") : NULL;
        CHECK(directory && source);
        if (!directory || !source) goto done_panic_case;
        const char *literal = (which == 0 || which == 5 || which == 7) ? (const char *)baseline_message
            : which == 1 ? "" : which == 2 ? "\\n\\t\\\"\\\\"
            : which == 3 ? long191 : long192;
        const uint8_t *decoded = which == 2 ? escaped_message : (const uint8_t *)literal;
        size_t length = which == 2 ? sizeof escaped_message - 1 : strlen(literal);
        if (which == 5) {
            snprintf(text, sizeof text, "%s    panic \"units must be positive\"\n%s", head, tail);
        } else if (which == 6) {
            snprintf(text, sizeof text, "%s    require units > 0 else { let message = \"units must be positive\" panic message }\n%s", head, tail);
        } else {
            snprintf(escaped_source, sizeof escaped_source, "    require units > 0 else { panic \"%s\" }\n", literal);
            snprintf(text, sizeof text, "%s%s%s", head, escaped_source, tail);
        }
        FILE *file = fopen(source, "wb"); CHECK(file != NULL);
        if (!file) goto done_panic_case;
        size_t text_length = strlen(text), written = fwrite(text, 1, text_length, file);
        int closed = fclose(file);
        CHECK(written == text_length && closed == 0);
        if (written != text_length || closed != 0) goto done_panic_case;
        session = sol_compilation_create(); CHECK(session != NULL);
        if (!session) goto done_panic_case;
        SolCompilationOutcome compiled = sol_compilation_compile_wasm_path(session, directory);
        CHECK(compiled == SOL_COMPILATION_SUCCEEDED);
        if (compiled != SOL_COMPILATION_SUCCEEDED) goto done_panic_case;
        CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED && validated);
        if (!validated) goto done_panic_case;
        SolEntrypointView entry;
        bool has_entry = sol_validated_ir_entrypoint(validated, &entry);
        CHECK(has_entry);
        if (!has_entry || !pipeline_build_ir(&validated->ir, &d, &p, entry.callable,
                SOL_MIR_PROGRAM_ROOT_ENTRY)) { CHECK(false); goto done_panic_case; }
        SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
        SolWasmScalarResult status = sol_wasm_scalar_build_scalar(&request, &output, &d);
        if (which == 4 || which == 6) {
            CHECK(status == SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE && output_zero(&output));
            printf("G rejected variant=%zu output-and-usage=empty\n", which);
            goto done_panic_case;
        }
        CHECK(status == SOL_WASM_SCALAR_OK);
        if (status != SOL_WASM_SCALAR_OK) goto done_panic_case;
        CHECK(sol_wasm_scalar_validate_scalar(&output.bytes) == SOL_WASM_SCALAR_OK);
        Provenance records[32]; size_t record_count = 0, panic_site = SIZE_MAX;
        size_t panic_record = 0, division_instruction = 0, division_site = 0, division_record = 0;
        for (size_t i = 0; i < p.n.failure_site_count; ++i)
            if (p.n.failure_sites[i].origin_kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_PANIC) {
                CHECK(panic_site == SIZE_MAX); panic_site = i;
            }
        bool decoded_records = provenance_decode(&output.bytes, records, 32, &record_count);
        bool found_panic = decoded_records && panic_site != SIZE_MAX
            && failure_record_for_site(&p, records, record_count, panic_site, &panic_record);
        bool found_division = decoded_records && failure_for_callable(&p, p.n.entries[0].callable,
            SOL_MIR_OPERATION_I64_DIV, &division_instruction, &division_site)
            && failure_record_for_site(&p, records, record_count, division_site, &division_record);
        CHECK(found_panic && (which == 5 ? !found_division
            : found_division && panic_record != division_record));
        const char *panic_text = strstr(text, "panic \"");
        const char *divide = strstr(text, "total / units");
        if (found_panic) {
            CHECK(panic_text && records[panic_record].start == (size_t)(panic_text - text)
                && records[panic_record].end == (size_t)(panic_text - text) + strlen(literal) + 8);
            if (found_division)
                CHECK(divide && records[division_record].start == (size_t)(divide - text)
                    && records[division_record].end == (size_t)(divide - text) + strlen("total / units"));
            CHECK(invoke_literal_panic(&output.bytes, p.n.entries[0].symbol.bytes,
                decoded, length, (int32_t)(panic_record + 1), 2, which == 5));
        }
        printf("G variant=%zu bytes=%zu panic-site=%zu division-site=%zu\n",
            which, length, panic_record + 1, found_division ? division_record + 1 : 0);
        if (which == 0) {
            static const uint8_t source_sha[] = {
                0x2b,0xbf,0x0f,0xac,0x79,0xdc,0xfa,0xfb,0xc7,0x16,0x45,0xbd,0xb2,0x49,0xdc,0x1b,
                0x46,0x8d,0xab,0x98,0xea,0xa0,0x0a,0xaf,0xee,0x83,0x65,0x7b,0x23,0x5f,0x3b,0xc5};
            static const uint8_t wasm_sha[] = {
                0xa3,0x35,0x5e,0x68,0xd3,0x06,0x79,0x38,0x51,0x70,0x03,0x37,0xaa,0x58,0x94,0xaf,
                0xc3,0x77,0x22,0x7f,0x8e,0xf6,0xe9,0x04,0x6f,0x1c,0x45,0x29,0x88,0x13,0xcd,0x75};
            SolMirLinkageDigest digest;
            CHECK(sol_mir_linkage_test_sha256(text, text_length, &digest)
                && !memcmp(digest.bytes, source_sha, sizeof source_sha));
            CHECK(sol_mir_linkage_test_sha256(output.bytes.bytes, output.bytes.count, &digest)
                && !memcmp(digest.bytes, wasm_sha, sizeof wasm_sha));
            const SolMir *mir = NULL;
            for (size_t i = 0; i < p.c.program.template_count; ++i)
                if (p.c.program.templates[i].callable == entry.callable) {
                    CHECK(mir == NULL); mir = &p.c.program.templates[i].mir;
                }
            CHECK(mir != NULL);
            if (mir) {
                SolInterpreterValue args[] = {
                    {.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = 1000},
                    {.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = 0}};
                SolMirEvaluateRequest mr = {.ir = &validated->ir, .entry = mir,
                    .arguments = args, .argument_count = 2};
                SolMirEvaluateResult result; sol_mir_evaluate_result_init(&result);
                CHECK(!sol_mir_evaluate(&mr, &result)
                    && result.diagnostic.code == SOL_INTERPRETER_PANIC
                    && !strcmp(result.diagnostic.message, (const char *)baseline_message)
                    && panic_text && result.diagnostic.file_offset == (size_t)(panic_text - text)
                    && validated->ir.file_count == 1
                    && result.diagnostic.span.start == validated->ir.files[0].aggregate_start
                        + (size_t)(panic_text - text)
                    && result.diagnostic.span.end - result.diagnostic.span.start == strlen("panic \"units must be positive\"")
                    && !strcmp(result.diagnostic.file, source));
                printf("G MIR panic code=%d file=%s span=%zu..%zu offset=%zu message=%s\n",
                    (int)result.diagnostic.code, result.diagnostic.file, result.diagnostic.span.start,
                    result.diagnostic.span.end, result.diagnostic.file_offset, result.diagnostic.message);
                sol_mir_evaluate_result_free(&result);
                args[1].as.integer = 4;
                sol_mir_evaluate_result_init(&result);
                CHECK(sol_mir_evaluate(&mr, &result) && result.value.kind == SOL_INTERPRETER_VALUE_INT64
                    && result.value.as.integer == 250);
                printf("G MIR recovery value=%" PRId64 "\n", result.value.as.integer);
                sol_mir_evaluate_result_free(&result);
            }
            CHECK(sol_wasm_scalar_build_scalar(&request, &baseline, &d) == SOL_WASM_SCALAR_OK
                && baseline.bytes.count == output.bytes.count
                && !memcmp(baseline.bytes.bytes, output.bytes.bytes, output.bytes.count));
            SolWasmScalarLimits limits = sol_wasm_scalar_default_limits();
            request.limits = &limits;
#define G_LIMIT(field, measured) do { \
    size_t exact = (measured); CHECK(exact > 1); \
    limits = sol_wasm_scalar_default_limits(); limits.field = exact; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK \
        && output.bytes.count == baseline.bytes.count \
        && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count)); \
    limits.field = exact - 1; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED \
        && output_zero(&output)); \
    limits.field = exact; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK \
        && output.bytes.count == baseline.bytes.count \
        && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count)); \
    printf("G " #field " exact=%zu below=%zu recovered\n", exact, exact - 1); \
} while (0)
            G_LIMIT(max_generated_nodes, baseline.usage.generated_nodes);
            G_LIMIT(max_output_bytes, baseline.usage.output_bytes);
#undef G_LIMIT
        }
done_panic_case:
        sol_wasm_scalar_output_free(&baseline);
        pipeline_free(&p); sol_diagnostics_free(&d);
        sol_validated_ir_free(validated); sol_compilation_free(session);
        if (source) (void)unlink(source);
        if (directory) (void)rmdir(directory);
        free(source); free(directory);
    }
    sol_wasm_scalar_output_free(&output);
}

typedef struct {
    size_t calls, returns, resume_count, drop_count;
    SolIrCallableId resumes[2];
    SolIrLocalId drops[5];
} LiteralPanicTrace;

static void literal_panic_trace(void *context, const SolMirTraceEvent *event) {
    LiteralPanicTrace *trace = context;
    if (event->kind == SOL_MIR_TRACE_CALL) ++trace->calls;
    if (event->kind == SOL_MIR_TRACE_RETURN) ++trace->returns;
    if (event->kind == SOL_MIR_TRACE_TERMINATOR
        && event->terminator_kind == SOL_MIR_TERM_RESUME_FAILURE) {
        if (trace->resume_count < 2) trace->resumes[trace->resume_count] = event->callable;
        ++trace->resume_count;
        printf("LP MIR pending resume callable=%zu depth=%zu block=%zu\n",
            event->callable, event->call_depth, event->block);
    }
    if (event->kind == SOL_MIR_TRACE_DROP && event->local != SOL_IR_NONE) {
        if (trace->drop_count < sizeof trace->drops / sizeof trace->drops[0])
            trace->drops[trace->drop_count] = event->local;
        ++trace->drop_count;
        printf("LP MIR cleanup callable=%zu depth=%zu local=%zu\n",
            event->callable, event->call_depth, event->local);
    }
}

static void test_scalar_panic_witness(bool chain) {
    char directory[512];
    snprintf(directory, sizeof directory, "%s/tests/emit_wasm_cli/scalar_panic_%s",
        SOL_TEST_SOURCE_DIR, chain ? "chain" : "cfg");
    Fixture f; Pipeline p; SolWasmScalarOutput output;
    fixture_init(&f); pipeline_init(&p); sol_wasm_scalar_output_init(&output);
    bool ready = fixture_load(&f, directory) && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(ready);
    if (!ready) goto done;
    const SolMir *mir = NULL;
    SolIrCallableId launch = named(&f.ir, "launch");
    CHECK(helper_panic_provider(&p, launch, &mir) == SOL_MIR_CALLEE_FOUND && mir);
    if (!mir) goto done;
    SolWasmScalarBuildRequest build = {&p.l, directory, NULL};
    CHECK(sol_wasm_scalar_build_scalar(&build, &output, &f.d) == SOL_WASM_SCALAR_OK);
    Provenance records[32]; size_t record_count = 0;
    CHECK(provenance_decode(&output.bytes, records, 32, &record_count));
    CHECK(p.n.call_count == (chain ? 2u : 0u));
    if (chain) {
        CHECK(scalar_failure_all_call_cleanup(&p));
        const SolMirMaterialization *m = &p.c.materialization;
        for (size_t i = 0; i < p.n.call_count; ++i) {
            const SolMirRuntimeCall *call = &p.n.calls[i];
            size_t resume = m->edges[call->failure_edge].block;
            size_t id = p.l.image_terminators[resume].cleanup_event;
            const SolMirRuntimeCleanupEvent *event = &p.q.events[id];
            const SolMirRuntimeCleanupTransition *t = &p.q.transitions[event->transitions.offset];
            CHECK(event->transitions.count == 1
                && t->failure_source == SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_PENDING
                && t->primary_failure_wins && t->actions.count != 0);
            printf("LP P3.6 call=%zu failure-edge=%zu resume-block=%zu event=%zu actions=%zu+%zu\n",
                i, call->failure_edge, resume, id, t->actions.offset, t->actions.count);
        }
    }

    SolIrCallableId relay = chain ? named(&f.ir, "relay") : SOL_IR_NONE;
    SolIrCallableId leaf = chain ? named(&f.ir, "leaf") : SOL_IR_NONE;
    SolIrLocalId launch_param = f.ir.roots[f.ir.callables[launch].parameters.offset];
    const int64_t inputs[] = {chain ? -1 : 3, chain ? INT64_MAX : -1, chain ? 1 : 2};
    const char *spans[] = {chain ? "panic \"leaf\\n\"" : "panic \"too many\"",
        chain ? "value + 1" : "panic \"\""};
    const char *base = f.ir.source_bytes;
    for (size_t i = 0; i < 3; ++i) {
        SolInterpreterValue argument = {.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = inputs[i]};
        LiteralPanicTrace trace = {0};
        SolMirEvaluateRequest request = {.ir = &f.ir, .entry = mir, .arguments = &argument,
            .argument_count = 1, .callee_provider = helper_panic_provider, .callee_context = &p,
            .limits = {.steps = 100000, .call_depth = 8, .value_nodes = 100000,
                .text_bytes = 100000, .host_calls = 1000}, .trace_events = 100000,
            .trace_observer = literal_panic_trace, .trace_context = &trace};
        SolMirEvaluateResult result; sol_mir_evaluate_result_init(&result);
        bool ok = sol_mir_evaluate(&request, &result);
        size_t rank = 0;
        CHECK(!result.trace_truncated && result.cleanup_actions == trace.drop_count);
        CHECK(trace.calls == (chain && i != 1 ? 3u : 1u));
        CHECK(trace.returns == (i == 2 ? (chain ? 3u : 1u) : 0u));
        CHECK(trace.resume_count == (chain && i == 0 ? 2u : 0u));
        if (chain && i == 0) CHECK(trace.resumes[0] == relay && trace.resumes[1] == launch);
        /* Each compound update drops the previous value of current. Both
         * exits then drop the final current before the parameter. */
        size_t drops = i == 1 ? 1 : chain ? 3 : (size_t)inputs[i] + 2;
        CHECK(trace.drop_count == drops && trace.drops[drops - 1] == launch_param);
        if (chain && i != 1) {
            CHECK(trace.drops[0] == f.ir.roots[f.ir.callables[leaf].parameters.offset]);
            CHECK(trace.drops[1] == f.ir.roots[f.ir.callables[relay].parameters.offset]);
        } else if (!chain && i != 1) {
            CHECK(trace.drops[0] < f.ir.local_count && !strcmp(f.ir.locals[trace.drops[0]].name, "current"));
            for (size_t j = 1; j < drops - 1; ++j) CHECK(trace.drops[j] == trace.drops[0]);
        }
        if (i == 2) {
            CHECK(ok && result.value.kind == SOL_INTERPRETER_VALUE_INT64
                && result.value.as.integer == (chain ? 10 : 2));
        } else {
            const char *span = strstr(base, spans[i]);
            bool overflow = chain && i == 1;
            CHECK(!ok && span && result.diagnostic.span.start == (size_t)(span - base)
                && result.diagnostic.span.end == (size_t)(span - base) + strlen(spans[i])
                && result.diagnostic.file_offset == (size_t)(span - base)
                && result.diagnostic.code == (overflow ? SOL_INTERPRETER_INTEGER_OVERFLOW : SOL_INTERPRETER_PANIC));
            if (!overflow)
                CHECK(!strcmp(result.diagnostic.message, chain ? "leaf\n" : i == 0 ? "too many" : ""));
            for (size_t j = 0; j < record_count; ++j) {
                if (records[j].tag != 3
                    || records[j].kind != (overflow ? SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_ARITHMETIC
                        : SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_PANIC)
                    || records[j].start != result.diagnostic.file_offset
                    || records[j].end != result.diagnostic.file_offset + strlen(spans[i])) continue;
                CHECK(rank == 0); rank = j + 1;
            }
            CHECK(rank != 0);
        }
        printf("LP MIR %s input=%" PRId64 " value=%" PRId64 " code=%d rank=%zu span=%zu..%zu calls=%zu resumes=%zu drops=%zu returns=%zu\n",
            chain ? "chain" : "cfg", inputs[i], ok ? result.value.as.integer : 0,
            result.diagnostic.code, rank, result.diagnostic.span.start, result.diagnostic.span.end,
            trace.calls, trace.resume_count, trace.drop_count, trace.returns);
        sol_mir_evaluate_result_free(&result);
    }
    p.l.authentication ^= 1;
    CHECK(sol_wasm_scalar_build_scalar(&build, &output, &f.d) == SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE
        && output_zero(&output));
    p.l.authentication ^= 1;
    CHECK(sol_wasm_scalar_build_scalar(&build, &output, &f.d) == SOL_WASM_SCALAR_OK);
done:
    sol_wasm_scalar_output_free(&output); pipeline_free(&p); fixture_free(&f);
}

static void test_scalar_nullary_panic(void) {
    const char *directory = SOL_TEST_SOURCE_DIR "/tests/conformance/p42_scalar_panic";
    const uint8_t detail[] = "not supported by P4.2";
    Fixture f; Pipeline p; SolWasmScalarOutput output;
    fixture_init(&f); pipeline_init(&p); sol_wasm_scalar_output_init(&output);
    bool ready = fixture_load(&f, directory) && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(ready);
    if (ready) {
        SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
        CHECK(sol_wasm_scalar_build_scalar(&request, &output, &f.d) == SOL_WASM_SCALAR_OK
            && p.n.entry_count == 1 && invoke_literal_panic(&output.bytes, p.n.entries[0].symbol.bytes,
                detail, sizeof detail - 1, 3, 0, true));
    }
    sol_wasm_scalar_output_free(&output); pipeline_free(&p); fixture_free(&f);
}

static void test_scalar_old(bool pair) {
    Pipeline p; SolDiagnostics d; SolWasmScalarOutput output;
    SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
    pipeline_init(&p); sol_diagnostics_init(&d); sol_wasm_scalar_output_init(&output);
    char *directory = test_artifact_root("old");
    char *source = directory ? joined_path(directory, "main.sol") : NULL;
    CHECK(directory && source);
    if (!directory || !source) goto done;
    const char *text = pair ? "module example.account_credit\n@entry\n"
        "public function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } "
        "requires { balance >= 0 } ensures { result >= old(balance) } { return balance + credit }\n"
        : "module example.account_credit\n@entry\n"
        "public function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } "
        "ensures { result >= old(balance) } { return balance + credit }\n";
    FILE *file = fopen(source, "w");
    CHECK(file != NULL);
    if (!file) goto done;
    int written = fprintf(file, "%s", text), closed = fclose(file);
    CHECK(written > 0 && closed == 0);
    if (written <= 0 || closed != 0) goto done;
    session = sol_compilation_create();
    CHECK(session != NULL);
    if (!session) goto done;
    CHECK(sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED);
    if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED || !validated) {
        CHECK(false); goto done;
    }
    SolEntrypointView entry;
    CHECK(sol_validated_ir_entrypoint(validated, &entry));
    if (!sol_validated_ir_entrypoint(validated, &entry)) goto done;
    bool built = pipeline_build_ir(&validated->ir, &d, &p, entry.callable, SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(built);
    if (!built) goto done;
    const SolMirOperations *operations = &p.c.operations;
    const SolMirMaterialization *m = &p.c.materialization;
    CHECK(operations->snapshot_count == 1 && operations->predicate_count == (pair ? 2u : 1u)
        && m->image_count == 1 && p.n.call_count == 0);
    if (operations->snapshot_count != 1 || m->image_count != 1) goto done;
    const SolMirOperationSnapshotPlan *snapshot = &operations->snapshots[0];
    CHECK(snapshot->instruction < m->instruction_count && snapshot->local < m->local_count
        && snapshot->instruction < p.l.image_instruction_count);
    if (snapshot->instruction >= m->instruction_count || snapshot->local >= m->local_count
        || snapshot->instruction >= p.l.image_instruction_count) goto done;
    const SolMirRuntimeLoweredImageInstruction *capture = &p.l.image_instructions[snapshot->instruction];
    CHECK(m->instructions[snapshot->instruction].kind == SOL_MIR_INST_CAPTURE_SNAPSHOT
        && capture->plan < p.l.semantic_plan_count);
    if (capture->plan < p.l.semantic_plan_count)
        CHECK(p.l.semantic_plans[capture->plan].arena == SOL_MIR_RUNTIME_LOWERED_SEMANTIC_SNAPSHOT
            && p.l.semantic_plans[capture->plan].plan == 0);
    size_t instruction = 0, site = 0;
    CHECK(failure_for_callable(&p, p.n.entries[0].callable, SOL_MIR_OPERATION_I64_ADD, &instruction, &site));
    size_t pre_violation = SIZE_MAX, pre_failure = SIZE_MAX;
    size_t post_violation = SIZE_MAX, post_failure = SIZE_MAX, final_block = SIZE_MAX;
    if (pair) {
        const SolMirMaterializedImage *image = &m->images[snapshot->image];
        const SolMirMaterializedTerminator *pre = &m->blocks[image->entry].terminator;
        const SolMirMaterializedTerminator *post = &m->blocks[image->contract_epilogue].terminator;
        CHECK(pre->kind == SOL_MIR_TERM_CHECK_CONTRACT && post->kind == SOL_MIR_TERM_CHECK_CONTRACT);
        CHECK(pre->satisfied_edge < m->edge_count && pre->violation_edge < m->edge_count
            && pre->failure_edge < m->edge_count && post->satisfied_edge < m->edge_count
            && post->violation_edge < m->edge_count && post->failure_edge < m->edge_count);
        if (pre->satisfied_edge >= m->edge_count || pre->violation_edge >= m->edge_count
            || pre->failure_edge >= m->edge_count || post->satisfied_edge >= m->edge_count
            || post->violation_edge >= m->edge_count || post->failure_edge >= m->edge_count) goto done;
        pre_violation = m->edges[pre->violation_edge].block;
        pre_failure = m->edges[pre->failure_edge].block;
        post_violation = m->edges[post->violation_edge].block;
        post_failure = m->edges[post->failure_edge].block;
        final_block = m->edges[post->satisfied_edge].block;
        /* Dispatcher pc is the image-relative materialized block index. */
        CHECK(image->entry - image->blocks.offset == 0
            && image->contract_epilogue - image->blocks.offset == 1
            && image->contract_body - image->blocks.offset == 2
            && pre_violation - image->blocks.offset == 3
            && pre_failure - image->blocks.offset == 4
            && final_block - image->blocks.offset == 5
            && post_violation - image->blocks.offset == 6
            && post_failure - image->blocks.offset == 7);
        CHECK(m->edges[pre->satisfied_edge].block == image->contract_body
            && capture->block == image->contract_body
            && p.l.image_blocks[image->contract_body].incoming_edges.count == 1
            && p.l.image_incoming_edges[p.l.image_blocks[image->contract_body].incoming_edges.offset].edge
                == pre->satisfied_edge
            && pre_violation != pre_failure && post_violation != post_failure);
        CHECK(p.l.image_blocks[pre_violation].incoming_edges.count == 1
            && p.l.image_incoming_edges[p.l.image_blocks[pre_violation].incoming_edges.offset].edge == pre->violation_edge
            && p.l.image_blocks[pre_failure].incoming_edges.count == 1
            && p.l.image_incoming_edges[p.l.image_blocks[pre_failure].incoming_edges.offset].edge == pre->failure_edge);
    }
    size_t return_drops = 0, violation_drops = 0, resume_drops = 0, arithmetic_drops = 0;
    for (size_t i = 0; i < p.q.event_count; ++i) {
        const SolMirRuntimeCleanupEvent *event = &p.q.events[i];
        if (event->phase == SOL_MIR_RUNTIME_CLEANUP_PHASE_PRE_STEP) continue;
        for (size_t q = 0; q < event->transitions.count; ++q) {
            const SolMirRuntimeCleanupTransition *t = &p.q.transitions[event->transitions.offset + q];
            size_t drops = 0;
            for (size_t a = 0; a < t->actions.count; ++a) {
                const SolMirRuntimeCleanupAction *drop = &p.q.actions[t->actions.offset + a];
                if (drop->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_SNAPSHOT) continue;
                ++drops;
                CHECK(drop->target == 0 && drop->recipe == snapshot->recipe
                    && drop->flags == 0 && drop->drop_path == SOL_MIR_RUNTIME_NONE
                    && t->event == i && event->owner == snapshot->image);
                if (event->kind == SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION
                    && event->operation == instruction
                    && t->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE) ++arithmetic_drops;
                else if (event->kind == SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
                    && event->block < m->block_count) {
                    SolMirTerminatorKind kind = m->blocks[event->block].terminator.kind;
                    if (kind == SOL_MIR_TERM_RETURN) ++return_drops;
                    else if (kind == SOL_MIR_TERM_CONTRACT_VIOLATION) ++violation_drops;
                    else if (kind == SOL_MIR_TERM_RESUME_FAILURE) ++resume_drops;
                    else CHECK(false);
                } else CHECK(false);
            }
            if (pair) {
                bool expected = event->kind == SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION
                    && event->operation == instruction && t->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE;
                expected |= event->kind == SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
                    && (event->block == post_violation || event->block == post_failure || event->block == final_block);
                CHECK(drops == (expected ? 1u : 0u));
            }
        }
    }
    CHECK(return_drops == 1 && violation_drops == 1 && resume_drops == 1 && arithmetic_drops == 1);
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    SolWasmScalarResult status = sol_wasm_scalar_build_scalar(&request, &output, &d);
    CHECK(status == SOL_WASM_SCALAR_OK);
    if (status != SOL_WASM_SCALAR_OK) goto done;
    int32_t pre_site = 0, post_site = 0, addition_site = 0;
    CHECK(invoke_old(&output.bytes, p.n.entries[0].symbol.bytes, pair, &pre_site, &post_site, &addition_site));
    Provenance records[32]; size_t count = 0, record = 0;
    CHECK(provenance_decode(&output.bytes, records, 32, &count));
    CHECK(failure_record_for_site(&p, records, count, site, &record));
    CHECK(addition_site > 0 && (size_t)addition_site == record + 1);
    const char *addition = strstr(text, "balance + credit");
    if (record < count) CHECK(addition && records[record].start == (size_t)(addition - text)
        && records[record].end == (size_t)(addition - text) + strlen("balance + credit"));
    size_t predicates = 0;
    const char *clause = strstr(text, "result >= old(balance)");
    for (size_t i = 0; i < count; ++i)
        if (records[i].tag == 3 && records[i].kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_RESULT) {
            ++predicates;
            const char *pre_clause = strstr(text, "balance >= 0");
            if (pair && (size_t)pre_site == i + 1)
                CHECK(pre_clause && records[i].start == (size_t)(pre_clause - text)
                    && records[i].end == (size_t)(pre_clause - text) + strlen("balance >= 0"));
            else CHECK(post_site > 0 && (size_t)post_site == i + 1
                    && clause && records[i].start == (size_t)(clause - text)
                    && records[i].end == (size_t)(clause - text) + strlen("result >= old(balance)"));
        }
    CHECK(predicates == (pair ? 2u : 1u));
    const SolMirMaterializedImage *image = &m->images[snapshot->image];
    size_t scratch = 0;
    for (size_t i = 0; i < image->blocks.count; ++i) {
        size_t n = m->blocks[image->blocks.offset + i].parameters.count;
        if (n > scratch) scratch = n;
    }
    size_t expected = 2 + image->values.count + image->temporaries.count
        + image->locals.count + image->temporaries.count + image->locals.count
        + scratch + 1 /* pc */ + 1 /* snapshot */ + 2 /* wrapper parameters */;
    CHECK(output.usage.locals == expected);
    size_t locals = output.usage.locals, blocks = output.usage.blocks;
    sol_wasm_scalar_output_free(&output);
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits();
    request.limits = &limits; limits.max_locals = locals;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    limits.max_locals = locals - 1;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d)
        == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
    limits = sol_wasm_scalar_default_limits(); limits.max_blocks = blocks;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    limits.max_blocks = blocks - 1;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d)
        == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
done:
    sol_wasm_scalar_output_free(&output); pipeline_free(&p); sol_diagnostics_free(&d);
    sol_validated_ir_free(validated); sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source); free(directory);
}

/* This is the actual source-to-lowered-program witness for lane C.  It does
 * not open any scalar admission gate: the new backend path must consume these
 * rows rather than manufacturing a call or a writeback in the test. */
static void test_scalar_inout_producer(void) {
    static const char text[] =
        "module example.account_inout\n\n"
        "function bump(value: inout Int64) -> () effects { pure }\n"
        "    requires { value > 0 }\n"
        "    ensures { value >= 10 } {\n"
        "    value = value + 1\n"
        "}\n\n"
        "@entry\n"
        "public function launch(input: Int64) -> Int64 effects { pure } {\n"
        "    var balance = input\n"
        "    bump(balance)\n"
        "    return balance\n"
        "}\n";
    static const unsigned char expected_source_sha[] = {
        0x75,0x82,0x52,0x01,0x89,0x44,0x43,0xc8,0x79,0x4c,0x9c,0xdf,0x17,0xb8,0x95,0xd5,
        0x15,0xcd,0xdf,0xab,0x67,0x4a,0xcb,0x38,0xce,0x0a,0xcb,0xf5,0xbd,0x13,0xff,0xf8
    };
    SolMirLinkageDigest source_digest = {0};
    CHECK(sol_mir_linkage_test_sha256(text, sizeof text - 1, &source_digest)
        && !memcmp(source_digest.bytes, expected_source_sha, sizeof expected_source_sha));
    Pipeline p;
    SolDiagnostics d;
    SolWasmScalarOutput output, baseline;
    SolCompilationSession *session = NULL;
    SolValidatedIr *validated = NULL;
    pipeline_init(&p);
    sol_diagnostics_init(&d);
    sol_wasm_scalar_output_init(&output);
    sol_wasm_scalar_output_init(&baseline);
    bool parent = test_artifact_parent();
    CHECK(parent);
    char *directory = parent ? test_artifact_root("inout-producer") : NULL;
    char *source = directory ? joined_path(directory, "main.sol") : NULL;
    CHECK(directory && source);
    if (!directory || !source) goto done;
    FILE *file = fopen(source, "wb");
    CHECK(file != NULL);
    if (!file) goto done;
    size_t written = fwrite(text, 1, sizeof text - 1, file);
    int closed = fclose(file);
    CHECK(written == sizeof text - 1 && closed == 0);
    if (written != sizeof text - 1 || closed != 0) goto done;
    session = sol_compilation_create();
    CHECK(session != NULL);
    if (!session) goto done;
    SolCompilationOutcome compiled = sol_compilation_compile_wasm_path(session, directory);
    CHECK(compiled == SOL_COMPILATION_SUCCEEDED);
    if (compiled != SOL_COMPILATION_SUCCEEDED) goto done;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED && validated);
    if (!validated) goto done;
    SolEntrypointView entry;
    bool has_entry = sol_validated_ir_entrypoint(validated, &entry);
    CHECK(has_entry);
    if (!has_entry) goto done;
    bool built = pipeline_build_ir(&validated->ir, &d, &p, entry.callable,
        SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(built);
    if (!built) goto done;
    bool valid = sol_mir_runtime_lowered_program_validate(&p.l, NULL);
    CHECK(valid);
    if (!valid) goto done;
    const SolMirMaterialization *m = &p.c.materialization;
    CHECK(p.n.call_count == 1 && p.l.call_count == 1 && p.n.entry_count == 1
        && p.c.linkage.callable_count == 2 && m->image_count == 2);
    if (p.n.call_count != 1 || p.l.call_count != 1 || p.n.entry_count != 1) goto done;
    const SolMirRuntimeCall *call = &p.n.calls[0];
    CHECK(call->image < m->image_count && call->block < m->block_count
        && call->signature < p.n.signature_count && call->operands.count == 1
        && call->operands.offset < p.n.operand_count && call->writebacks.count == 1
        && call->writebacks.offset < p.n.writeback_count);
    if (call->image >= m->image_count || call->block >= m->block_count
        || call->signature >= p.n.signature_count || call->operands.count != 1
        || call->operands.offset >= p.n.operand_count || call->writebacks.count != 1
        || call->writebacks.offset >= p.n.writeback_count) goto done;
    const SolMirRuntimeSignature *sig = &p.n.signatures[call->signature];
    const SolMirMaterializedTerminator *term = &m->blocks[call->block].terminator;
    const SolMirRuntimeOperand *operand = &p.n.operands[call->operands.offset];
    const SolMirRuntimeWriteback *writeback = &p.n.writebacks[call->writebacks.offset];
    CHECK(sig->result_class == SOL_MIR_RUNTIME_RESULT_UNIT && sig->slots.count == 1
        && sig->slots.offset < p.n.signature_slot_count);
    if (sig->slots.count != 1 || sig->slots.offset >= p.n.signature_slot_count) goto done;
    const SolMirRuntimeSignatureSlot *slot = &p.n.signature_slots[sig->slots.offset];
    CHECK(slot->role == SOL_MIR_RUNTIME_SLOT_PARAMETER && slot->formal == 0
        && slot->access == SOL_ACCESS_EXCLUSIVE && operand->signature_slot == sig->slots.offset
        && operand->value.kind == SOL_MIR_RUNTIME_VALUE_MATERIALIZED_PLACE
        && operand->value.id < m->place_count && !writeback->receiver
        && writeback->formal == 0 && writeback->operand == call->operands.offset
        && writeback->place == operand->value.id && writeback->recipe == slot->recipe);
    if (operand->value.id >= m->place_count) goto done;
    const SolMirMaterializedPlace *place = &m->places[operand->value.id];
    CHECK(place->instance == call->image && place->projections.count == 0
        && place->local < m->local_count);
    if (place->local >= m->local_count) goto done;
    const SolMirMaterializedLocal *local = &m->locals[place->local];
    CHECK(local->instance == call->image && local->kind == SOL_MIR_MATERIALIZED_LOCAL_BODY
        && local->access == SOL_ACCESS_OWNED && place->root_type == local->type
        && place->final_type == local->type && local->type < p.c.layout.type_count
        && p.c.layout.types[local->type].recipe == slot->recipe);
    CHECK(term->kind == SOL_MIR_TERM_INVOKE && term->arguments.count == 1
        && term->arguments.offset < m->call_argument_count && term->writebacks.count == 1
        && term->writebacks.offset < m->writeback_count
        && term->normal_edge == call->normal_edge && term->failure_edge == call->failure_edge
        && call->result.kind == SOL_MIR_RUNTIME_VALUE_NONE
        && call->result.id == SOL_MIR_RUNTIME_NONE && term->result < m->value_count);
    if (term->result < m->value_count && m->values[term->result].type < p.c.layout.type_count)
        CHECK(p.c.layout.types[m->values[term->result].type].recipe == sig->result);
    else CHECK(false);
    if (term->arguments.count != 1 || term->arguments.offset >= m->call_argument_count
        || term->writebacks.count != 1 || term->writebacks.offset >= m->writeback_count
        || term->normal_edge >= m->edge_count || term->failure_edge >= m->edge_count) goto done;
    const SolMirMaterializedCallArgument *argument = &m->call_arguments[term->arguments.offset];
    const SolMirMaterializedWriteback *materialized = &m->writebacks[term->writebacks.offset];
    CHECK(argument->formal == 0 && argument->access == SOL_ACCESS_EXCLUSIVE
        && argument->place == operand->value.id && argument->type == local->type
        && !materialized->receiver && materialized->formal == 0
        && materialized->place == operand->value.id && materialized->type == local->type);
    const SolMirMaterializedEdge *normal = &m->edges[term->normal_edge];
    const SolMirMaterializedEdge *failure = &m->edges[term->failure_edge];
    CHECK(normal->arguments.count == 1 && normal->arguments.offset < m->edge_value_count
        && m->edge_values[normal->arguments.offset] == term->result
        && failure->arguments.count == 0 && failure->block < m->block_count
        && m->blocks[failure->block].terminator.kind == SOL_MIR_TERM_RESUME_FAILURE);
    CHECK(call->block < p.l.image_terminator_count);
    if (call->block >= p.l.image_terminator_count) goto done;
    size_t event_id = p.l.image_terminators[call->block].cleanup_event;
    CHECK(event_id < p.q.event_count);
    if (event_id >= p.q.event_count) goto done;
    const SolMirRuntimeCleanupEvent *event = &p.q.events[event_id];
    size_t normal_writes = 0, other_writes = 0, normal_routes = 0, failure_routes = 0;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *route = &p.q.transitions[event->transitions.offset + i];
        normal_routes += route->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_NORMAL;
        failure_routes += route->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_FAILURE;
        CHECK(route->event == event_id && route->primary_failure_wins);
        if (route->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_NORMAL)
            CHECK(route->continuation == term->normal_edge && route->destination == normal->block);
        if (route->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_FAILURE)
            CHECK(route->continuation == term->failure_edge && route->destination == failure->block
                && route->failure_source == SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_LOCAL_OR_PENDING);
        for (size_t j = 0; j < route->actions.count; ++j) {
            const SolMirRuntimeCleanupAction *action = &p.q.actions[route->actions.offset + j];
            if (action->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_WRITEBACK) continue;
            if (route->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_NORMAL) {
                ++normal_writes;
                CHECK(action->target == operand->value.id && action->recipe == slot->recipe
                    && action->flags == SOL_MIR_RUNTIME_CLEANUP_ACTION_NORMAL_ONLY
                    && action->drop_path == SOL_MIR_RUNTIME_NONE);
                printf("C writeback action=%zu event=%zu place=%zu recipe=%zu normal-edge=%zu\n",
                    route->actions.offset + j, event_id, action->target, action->recipe, term->normal_edge);
            } else ++other_writes;
        }
    }
    CHECK(normal_routes == 1 && failure_routes == 1 && normal_writes == 1 && other_writes == 0);
    size_t total_writes = 0;
    for (size_t i = 0; i < p.q.action_count; ++i)
        total_writes += p.q.actions[i].kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_WRITEBACK;
    CHECK(total_writes == 1);
    if (failure->block < p.l.image_terminator_count) {
        size_t resume_event = p.l.image_terminators[failure->block].cleanup_event;
        CHECK(resume_event < p.q.event_count);
        if (resume_event < p.q.event_count) {
            const SolMirRuntimeCleanupEvent *resume = &p.q.events[resume_event];
            CHECK(resume->transitions.count == 1 && resume->transitions.offset < p.q.transition_count);
            if (resume->transitions.count == 1 && resume->transitions.offset < p.q.transition_count) {
                const SolMirRuntimeCleanupTransition *pending = &p.q.transitions[resume->transitions.offset];
                CHECK(pending->primary_failure_wins
                    && pending->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE
                    && pending->failure_source == SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_PENDING
                    && pending->failure_site == SOL_MIR_RUNTIME_NONE && pending->failure_mask == 0);
                printf("C resume block=%zu event=%zu pending-primary\n", failure->block, resume_event);
            }
        }
    } else CHECK(false);
    printf("C producer call=0 image=%zu block=%zu place=%zu local=%zu event=%zu normal=%zu failure=%zu\n",
        call->image, call->block, operand->value.id, place->local, event_id,
        term->normal_edge, term->failure_edge);
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    SolWasmScalarResult status = sol_wasm_scalar_build_scalar(&request, &output, &d);
    CHECK(status == SOL_WASM_SCALAR_OK);
    if (status != SOL_WASM_SCALAR_OK) goto done;
    CHECK(sol_wasm_scalar_validate_scalar(&output.bytes) == SOL_WASM_SCALAR_OK);
    static const unsigned char expected_sha[] = {
        0x45,0x8d,0x36,0xda,0x6f,0x0f,0x6a,0xbb,0x51,0xba,0xe8,0x1d,0x67,0xa0,0xd6,0xb5,
        0xdd,0x9b,0xbb,0x53,0x17,0xd6,0x53,0x6c,0x36,0x1f,0xed,0xe6,0xd0,0x58,0x95,0x35
    };
    SolMirLinkageDigest digest = {0};
    CHECK(sol_mir_linkage_test_sha256(output.bytes.bytes, output.bytes.count, &digest)
        && !memcmp(digest.bytes, expected_sha, sizeof expected_sha));
    CHECK(p.c.operations.predicate_body_count == 2 && p.c.operations.predicate_block_count == 2
        && p.c.operations.predicate_value_count == 6 && p.c.operations.predicate_edge_count == 0
        && output.usage.blocks == m->block_count + 2
        && output.usage.values == m->value_count + 6 && output.usage.edges == m->edge_count);
    size_t expected_locals = 1; /* wrapper parameter */
    for (size_t i = 0; i < p.c.linkage.callable_count; ++i) {
        size_t image_id = p.c.linkage.callables[i].instance;
        CHECK(image_id < m->image_count);
        if (image_id >= m->image_count) goto done;
        const SolMirMaterializedImage *image = &m->images[image_id];
        size_t scratch = 1;
        for (size_t b = 0; b < image->blocks.count; ++b)
            if (m->blocks[image->blocks.offset + b].parameters.count > scratch)
                scratch = m->blocks[image->blocks.offset + b].parameters.count;
        expected_locals += 1 + image->values.count + image->temporaries.count
            + image->locals.count + image->temporaries.count + image->locals.count + scratch + 1;
    }
    CHECK(output.usage.locals == expected_locals);
    Provenance records[32]; size_t record_count = 0;
    CHECK(provenance_decode(&output.bytes, records, 32, &record_count));
    size_t helper_image = p.c.linkage.callables[call->internal].instance;
    const char *helper_symbol = p.c.linkage.callables[call->internal].symbol.bytes;
    CHECK(helper_image < m->image_count);
    if (helper_image >= m->image_count) goto done;
    const SolMirMaterializedImage *helper = &m->images[helper_image];
    size_t helper_formal = SIZE_MAX, formal_count = 0;
    for (size_t i = 0; i < helper->locals.count; ++i) {
        size_t id = helper->locals.offset + i;
        if (id < m->local_count && m->locals[id].kind == SOL_MIR_MATERIALIZED_LOCAL_PARAMETER
            && m->locals[id].ordinal == 0 && m->locals[id].access == SOL_ACCESS_EXCLUSIVE) {
            helper_formal = id;
            ++formal_count;
        }
    }
    CHECK(formal_count == 1 && helper->source_callable < validated->ir.callable_count);
    if (formal_count != 1 || helper->source_callable >= validated->ir.callable_count) goto done;
    const SolIrCallable *helper_source = &validated->ir.callables[helper->source_callable];
    CHECK(helper_source->parameters.count == 1 && helper_source->parameters.offset < validated->ir.root_count
        && validated->ir.roots[helper_source->parameters.offset] == m->locals[helper_formal].source_local);
    for (size_t i = 0; i < p.c.operations.predicate_body_count; ++i) {
        const SolMirPredicateBody *body = &p.c.operations.predicate_bodies[i];
        CHECK(body->instance == helper_image && body->inputs.count == 1
            && body->inputs.offset < p.c.operations.predicate_input_count);
        if (body->inputs.count != 1 || body->inputs.offset >= p.c.operations.predicate_input_count) continue;
        const SolMirPredicateInput *input = &p.c.operations.predicate_inputs[body->inputs.offset];
        CHECK(input->kind == SOL_MIR_PREDICATE_INPUT_PARAMETER && input->ordinal == 0
            && input->access == SOL_ACCESS_EXCLUSIVE && input->recipe == slot->recipe);
    }
    printf("C helper image=%zu formal=%zu source-local=%zu predicates=2\n",
        helper_image, helper_formal, m->locals[helper_formal].source_local);
    const char *spans[] = {"value > 0", "value >= 10", "value + 1"};
    int64_t inputs[] = {0, 1, INT64_MAX};
    SolInterpreterCode codes[] = {SOL_INTERPRETER_REQUIRE_VIOLATION,
        SOL_INTERPRETER_ENSURE_VIOLATION, SOL_INTERPRETER_INTEGER_OVERFLOW};
    for (size_t k = 0; k < 3; ++k) {
        const char *span = strstr(text, spans[k]);
        CHECK(span != NULL);
        if (!span) continue;
        SolInterpreterResult interpreted;
        CHECK(!sol_validated_ir_interpret_run_i64(validated, &inputs[k], 1, &interpreted)
            && interpreted.diagnostic.code == codes[k]
            && interpreted.diagnostic.span.start == (size_t)(span - text)
            && interpreted.diagnostic.span.end == (size_t)(span - text) + strlen(spans[k]));
        sol_interpreter_result_free(&interpreted);
        size_t matches = 0;
        for (size_t i = 0; i < record_count; ++i) {
            const Provenance *r = &records[i];
            if (r->tag != 3 || r->path_length != 8 || memcmp(r->path, "main.sol", 8)
                || r->start != (size_t)(span - text)
                || r->end != (size_t)(span - text) + strlen(spans[k])
                || r->symbol_length != strlen(helper_symbol)
                || memcmp(r->symbol, helper_symbol, r->symbol_length)) continue;
            size_t site_matches = 0;
            for (size_t s = 0; s < p.n.failure_site_count; ++s) {
                const SolMirRuntimeFailureSite *site = &p.n.failure_sites[s];
                if (site->source.start != r->start || site->source.end != r->end
                    || site->origin_kind != r->kind) continue;
                if (k < 2 && site->origin_kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_RESULT
                    && site->owner < p.c.operations.predicate_body_count
                    && p.c.operations.predicate_bodies[site->owner].instance == helper_image
                    && site->block < p.l.predicate_terminator_count
                    && p.l.predicate_terminators[site->block].failure_site == s) {
                    const SolMirRuntimeLoweredPredicateTerminator *row = &p.l.predicate_terminators[site->block];
                    CHECK(row->body == site->owner && row->cleanup_event < p.q.event_count
                        && site->allowed_codes == (UINT32_C(1) << ((k == 0 ? 13 : 14) - 1)));
                    if (row->cleanup_event < p.q.event_count) {
                        const SolMirRuntimeCleanupEvent *predicate_event = &p.q.events[row->cleanup_event];
                        CHECK(predicate_event->producer == SOL_MIR_RUNTIME_CLEANUP_PRODUCER_PREDICATE_RESULT
                            && predicate_event->owner == site->owner && predicate_event->block == site->block
                            && predicate_event->inherited_failure_site == s);
                        printf("C predicate body=%zu block=%zu event=%zu site=%zu\n",
                            site->owner, site->block, row->cleanup_event, s);
                    }
                    ++site_matches;
                }
                if (k == 2 && site->origin_kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_ARITHMETIC
                    && site->owner == helper_image && site->instruction < p.l.image_instruction_count
                    && p.l.image_instructions[site->instruction].failure_site == s) {
                    const SolMirOperationArithmeticPlan *plan = plan_at(&p, site->instruction);
                    CHECK(plan && plan->image == helper_image && plan->opcode == SOL_MIR_OPERATION_I64_ADD
                        && plan->failures == SOL_MIR_OPERATION_FAILURE_OVERFLOW
                        && site->allowed_codes == (UINT32_C(1) << (2 - 1)));
                    printf("C add instruction=%zu block=%zu site=%zu\n",
                        site->instruction, site->block, s);
                    ++site_matches;
                }
            }
            CHECK(site_matches == 1);
            printf("C site=%zu rank=%zu span=%u..%u helper=%zu\n",
                k, i + 1, r->start, r->end, helper_image);
            ++matches;
        }
        CHECK(matches == 1);
    }
    printf("C usage blocks=%zu values=%zu edges=%zu locals=%zu nodes=%zu work=%zu scratch=%zu owned=%zu bytes=%zu\n",
        output.usage.blocks, output.usage.values, output.usage.edges, output.usage.locals,
        output.usage.generated_nodes, output.usage.work_bytes, output.usage.scratch_bytes,
        output.usage.owned_bytes, output.usage.output_bytes);
    baseline = output;
    sol_wasm_scalar_output_init(&output);
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits();
    request.limits = &limits;
    SolWasmScalarTestCallCatalogEntry catalog_row;
    SolWasmScalarTestCallCatalog catalog = {0};
    CHECK(sol_wasm_scalar_test_call_catalog(&request, &catalog_row, 1, &catalog) == SOL_WASM_SCALAR_OK
        && catalog.calls == 1 && catalog.edges == 1 && !catalog.has_cycle
        && catalog_row.caller_image == call->image && catalog_row.caller_block == call->block
        && catalog_row.callee_callable == call->internal && catalog_row.result_class == SOL_MIR_RUNTIME_RESULT_UNIT
        && catalog_row.normal_edge == term->normal_edge && catalog_row.failure_edge == term->failure_edge);
    size_t catalog_work = catalog.work_bytes;
    CHECK(catalog_work > 1);
    limits.max_work_bytes = catalog_work;
    CHECK(sol_wasm_scalar_test_call_catalog(&request, &catalog_row, 1, &catalog) == SOL_WASM_SCALAR_OK
        && catalog.work_bytes == catalog_work);
    limits.max_work_bytes = catalog_work - 1;
    CHECK(sol_wasm_scalar_test_call_catalog(&request, &catalog_row, 1, &catalog)
        == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED);
    limits.max_work_bytes = catalog_work;
    CHECK(sol_wasm_scalar_test_call_catalog(&request, &catalog_row, 1, &catalog) == SOL_WASM_SCALAR_OK
        && catalog.work_bytes == catalog_work);
    printf("C catalog work exact=%zu rejected=%zu recovered\n", catalog_work, catalog_work - 1);
#define C_LIMIT(field, measured) do { \
    size_t value = (measured); \
    CHECK(value > 1); \
    limits = sol_wasm_scalar_default_limits(); limits.field = value; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&output.usage, &baseline.usage) && output.bytes.count == baseline.bytes.count \
        && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count)); \
    sol_wasm_scalar_output_free(&output); limits.field = value - 1; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED \
        && output_zero(&output)); \
    limits.field = value; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&output.usage, &baseline.usage) && output.bytes.count == baseline.bytes.count \
        && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count)); \
    sol_wasm_scalar_output_free(&output); \
    printf("C " #field " exact=%zu rejected=%zu recovered\n", value, value - 1); \
} while (0)
    C_LIMIT(max_locals, baseline.usage.locals);
    C_LIMIT(max_blocks, baseline.usage.blocks);
    C_LIMIT(max_values, baseline.usage.values);
    C_LIMIT(max_edges, baseline.usage.edges);
    C_LIMIT(max_generated_nodes, baseline.usage.generated_nodes);
    C_LIMIT(max_provenance_records, baseline.usage.provenance_records);
    C_LIMIT(max_work_bytes, baseline.usage.work_bytes);
    C_LIMIT(max_scratch_bytes, baseline.usage.scratch_bytes);
    C_LIMIT(max_owned_bytes, baseline.usage.owned_bytes);
    C_LIMIT(max_output_bytes, baseline.usage.output_bytes);
#undef C_LIMIT
done:
    sol_wasm_scalar_output_free(&baseline);
    sol_wasm_scalar_output_free(&output);
    pipeline_free(&p);
    sol_diagnostics_free(&d);
    sol_validated_ir_free(validated);
    sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source);
    free(directory);
}

static void test_scalar_composed_case(int mode) {
    bool calculator = mode == 3, helper = mode == 1 || calculator, compound = mode == 2 || calculator;
    Pipeline p; SolDiagnostics d; SolWasmScalarOutput output, baseline;
    SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
    pipeline_init(&p); sol_diagnostics_init(&d); sol_wasm_scalar_output_init(&output);
    sol_wasm_scalar_output_init(&baseline);
    char *directory = test_artifact_root("composed");
    char *source = directory ? joined_path(directory, "main.sol") : NULL;
    CHECK(directory && source);
    if (!directory || !source) goto done;
    const char *text = calculator ? "module example.minimum_order\n\n"
        "function calculate_total(price: Int64, units: Int64) -> Int64 effects { pure } {\n"
        "    return price * units\n}\n\n@entry\n"
        "public function launch(price: Int64, units: Int64) -> Int64 effects { pure }\n"
        "    requires { price >= 0 && units > 0 }\n"
        "    ensures { result >= 100 } {\n"
        "    return calculate_total(price, units)\n}\n"
        : helper ? "module example.composed\n"
        "function calculate_total(subtotal: Int64, discount: Int64) -> Int64 effects { pure } { return subtotal - discount }\n"
        "@entry\npublic function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } "
        "requires { subtotal >= 0 } ensures { result >= 0 } { return calculate_total(subtotal, discount) }\n"
        : compound ? "module example.mixed_compound\n@entry\n"
        "public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } "
        "requires { subtotal >= 0 && discount >= 0 } ensures { result >= 0 } { return subtotal - discount }\n"
        : "module example.composed\n@entry\n"
        "public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } "
        "requires { subtotal >= 0 } ensures { result >= 0 } { return subtotal - discount }\n";
    if (calculator) {
        static const unsigned char source_sha[32] = {
            0x9c, 0xbc, 0x7c, 0x49, 0x33, 0x2e, 0x9b, 0x2a,
            0x9b, 0x54, 0x27, 0x9d, 0x49, 0xd6, 0x19, 0xa2,
            0xb2, 0x0f, 0x17, 0x18, 0xe9, 0xc9, 0x57, 0x80,
            0x6f, 0x94, 0x69, 0xa1, 0xaa, 0xb7, 0x55, 0x38,
        };
        SolMirLinkageDigest digest = {0};
        CHECK(sol_mir_linkage_test_sha256((const uint8_t *)text, strlen(text), &digest)
            && !memcmp(digest.bytes, source_sha, sizeof source_sha));
    }
    FILE *file = fopen(source, "w");
    CHECK(file != NULL);
    if (!file) goto done;
    int written = fprintf(file, "%s", text);
    int closed = fclose(file);
    CHECK(written > 0 && closed == 0);
    if (written <= 0 || closed != 0) goto done;
    session = sol_compilation_create();
    CHECK(session != NULL);
    if (!session) goto done;
    CHECK(sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED);
    if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED || !validated) {
        CHECK(false); goto done;
    }
    SolEntrypointView entry;
    CHECK(sol_validated_ir_entrypoint(validated, &entry));
    if (!sol_validated_ir_entrypoint(validated, &entry)) goto done;
    bool built = pipeline_build_ir(&validated->ir, &d, &p, entry.callable, SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(built);
    if (!built) goto done;
    if (compound) {
        CHECK(p.l.authentication && p.n.entry_count == 1 && p.c.linkage.callable_count == (calculator ? 2u : 1u)
            && p.c.materialization.image_count == (calculator ? 2u : 1u) && p.n.entries[0].callable < p.c.linkage.callable_count);
        if (!p.l.authentication || p.n.entry_count != 1
            || p.n.entries[0].callable >= p.c.linkage.callable_count) goto done;
        if (!calculator) CHECK(!strcmp(p.n.entries[0].symbol.bytes,
            "sol.e1.dac5c674e4c75ac539a1180dee3f40ae.9202bb8ad0bc4aec31f3d67ee565d14dbad82e0c2146acb8e6098c10956859a0"));
    }
    if (calculator) {
        /* Inspect the actual lowered producer rows before invoking scalar admission. */
        CHECK(p.l.authentication && p.n.call_count == 1 && p.l.call_count == 1
            && p.c.materialization.image_count == 2 && p.c.linkage.callable_count == 2
            && p.c.operations.predicate_body_count == 2 && p.c.operations.predicate_block_count == 5
            && p.c.operations.predicate_value_count == 11 && p.c.operations.predicate_edge_count == 4
            && p.c.operations.predicate_edge_value_count == 2);
        if (p.n.call_count == 1) {
            const SolMirRuntimeCall *call = &p.n.calls[0];
            CHECK(call->owner_kind == SOL_MIR_RUNTIME_CALL_OWNER_IMAGE
                && call->target_kind == SOL_MIR_RUNTIME_TARGET_DIRECT_INTERNAL
                && call->operands.count == 2 && call->block < p.c.materialization.block_count
                && call->block < p.l.image_terminator_count);
            if (call->block < p.c.materialization.block_count && call->block < p.l.image_terminator_count)
                CHECK(p.c.materialization.blocks[call->block].terminator.kind == SOL_MIR_TERM_INVOKE
                    && p.l.image_terminators[call->block].call == 0);
        }
        size_t multiply = 0, site = 0;
        CHECK(failure_for(&p, SOL_MIR_OPERATION_I64_MUL, false, &multiply, &site));
        if (multiply < p.c.materialization.instruction_count)
            CHECK(p.c.materialization.instructions[multiply].kind == SOL_MIR_INST_BINARY);
    }
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    SolWasmScalarResult status = sol_wasm_scalar_build_scalar(&request, &output, &d);
    CHECK(status == SOL_WASM_SCALAR_OK);
    if (status != SOL_WASM_SCALAR_OK) goto done;
    int32_t pre = 0, post = 0, overflow = 0;
    if (compound) {
        /* The identical CLI source's same-instance packets are 13/3 and 14/4. */
        pre = calculator ? 5 : 3; post = calculator ? 6 : 4; overflow = calculator ? 4 : 5;
    } else CHECK(invoke_checked_price(&output.bytes, p.n.entries[0].symbol.bytes,
        &post, false, &overflow, &pre));
    CHECK(pre > 0 && post > 0 && overflow > 0 && pre != post && pre != overflow && post != overflow);
    Provenance records[32]; size_t count = 0;
    CHECK(provenance_decode(&output.bytes, records, 32, &count));
    size_t contract_count = 0, pending[2] = {SIZE_MAX, SIZE_MAX};
    for (size_t block = 0; block < p.c.materialization.block_count; ++block) {
        const SolMirMaterializedTerminator *term = &p.c.materialization.blocks[block].terminator;
        if (term->kind != SOL_MIR_TERM_CHECK_CONTRACT) continue;
        if (contract_count < 2 && term->failure_edge < p.c.materialization.edge_count)
            pending[contract_count] = p.c.materialization.edges[term->failure_edge].block;
        ++contract_count;
        const SolMirRuntimeLoweredImageTerminator *row = &p.l.image_terminators[block];
        CHECK(row->plan < p.l.semantic_plan_count && row->cleanup_event < p.q.event_count);
        if (row->plan >= p.l.semantic_plan_count || row->cleanup_event >= p.q.event_count) continue;
        const SolMirRuntimeLoweredSemanticPlan *semantic = &p.l.semantic_plans[row->plan];
        CHECK(semantic->plan < p.c.operations.predicate_count);
        if (semantic->plan >= p.c.operations.predicate_count) continue;
        const SolMirOperationPredicatePlan *plan = &p.c.operations.predicates[semantic->plan];
        const SolMirRuntimeCleanupEvent *event = &p.q.events[row->cleanup_event];
        size_t violations = 0;
        for (size_t q = 0; q < event->transitions.count; ++q) {
            const SolMirRuntimeCleanupTransition *transition = &p.q.transitions[event->transitions.offset + q];
            if (transition->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_CONTRACT_VIOLATION) continue;
            ++violations;
            CHECK(transition->failure_site < p.n.failure_site_count);
            if (transition->failure_site >= p.n.failure_site_count) continue;
            const SolMirRuntimeFailureSite *site = &p.n.failure_sites[transition->failure_site];
            int32_t observed = term->contract_phase == SOL_CONTRACT_REQUIRES ? pre : post;
            const char *clause = term->contract_phase == SOL_CONTRACT_REQUIRES
                ? (calculator ? "price >= 0 && units > 0"
                    : compound ? "subtotal >= 0 && discount >= 0" : "subtotal >= 0")
                : calculator ? "result >= 100" : "result >= 0";
            const char *at = strstr(text, clause);
            CHECK(site->origin_kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_RESULT
                && site->owner == plan->body && observed > 0 && (size_t)observed <= count);
            if (observed > 0 && (size_t)observed <= count) {
                const Provenance *record = &records[(size_t)observed - 1];
                CHECK(at && record->tag == 3 && record->kind == site->origin_kind
                    && record->start == site->source.start && record->end == site->source.end
                    && record->start == (size_t)(at - text)
                    && record->end == (size_t)(at - text) + strlen(clause));
            }
            if (compound) {
                size_t image = p.c.linkage.callables[p.n.entries[0].callable].instance;
                size_t matched = SIZE_MAX;
                CHECK(plan->body < p.c.operations.predicate_body_count);
                if (plan->body < p.c.operations.predicate_body_count) {
                    const SolMirPredicateBody *body = &p.c.operations.predicate_bodies[plan->body];
                    CHECK(body->owner_kind == SOL_MIR_PREDICATE_OWNER_INSTANCE
                        && body->instance == image && site->block >= body->blocks.offset
                        && site->block - body->blocks.offset < body->blocks.count
                        && site->block < p.c.operations.predicate_block_count
                        && p.c.operations.predicate_blocks[site->block].terminator.kind == SOL_MIR_PREDICATE_TERM_RETURN);
                }
                CHECK(failure_record(&p, records, count, transition->failure_site, &matched)
                    && matched + 1 == (size_t)observed);
                if (at) printf("%s %s rank=%d span=%zu..%zu body=%zu image=%zu\n",
                    calculator ? "F" : "B05",
                    term->contract_phase == SOL_CONTRACT_REQUIRES ? "requires" : "ensures",
                    observed, (size_t)(at - text), (size_t)(at - text) + strlen(clause),
                    plan->body, image);
            }
        }
        CHECK(violations == 1);
    }
    CHECK(contract_count == 2);
    SolMirLinkageCallableId arithmetic_callable = p.n.entries[0].callable;
    if (helper) {
        arithmetic_callable = SOL_MIR_LINKAGE_NONE;
        SolIrCallableId source_helper = named(&validated->ir, "calculate_total");
        for (size_t i = 0; i < p.c.linkage.callable_count; ++i) {
            size_t image = p.c.linkage.callables[i].instance;
            if (image < p.c.materialization.image_count
                && p.c.materialization.images[image].source_callable == source_helper)
                arithmetic_callable = i;
        }
        CHECK(p.n.call_count == 1 && p.l.call_count == 1 && p.c.linkage.callable_count == 2
            && arithmetic_callable != SOL_MIR_LINKAGE_NONE && pending[0] != SIZE_MAX
            && pending[1] != SIZE_MAX && pending[0] != pending[1]);
        if (p.n.call_count == 1 && p.n.calls[0].failure_edge < p.c.materialization.edge_count) {
            size_t call_pending = p.c.materialization.edges[p.n.calls[0].failure_edge].block;
            CHECK(call_pending != pending[0] && call_pending != pending[1]
                && call_pending < p.c.materialization.block_count
                && p.c.materialization.blocks[call_pending].terminator.kind == SOL_MIR_TERM_RESUME_FAILURE
                && call_pending < p.l.image_block_count
                && p.l.image_blocks[call_pending].incoming_edges.count == 1);
            for (size_t i = 0; i < 2; ++i)
                CHECK(pending[i] < p.c.materialization.block_count
                    && p.c.materialization.blocks[pending[i]].terminator.kind == SOL_MIR_TERM_RESUME_FAILURE);
        }
    }
    size_t instruction = 0, site = 0, record = 0;
    CHECK(failure_for_callable(&p, arithmetic_callable, calculator ? SOL_MIR_OPERATION_I64_MUL : SOL_MIR_OPERATION_I64_SUB,
        &instruction, &site));
    CHECK(failure_record_for_site(&p, records, count, site, &record));
    CHECK(overflow > 0 && record + 1 == (size_t)overflow);
    if ((helper || compound) && record < count) {
        const char *operation = calculator ? "price * units" : "subtotal - discount";
        const char *span = strstr(text, operation);
        const char *symbol = arithmetic_callable < p.c.linkage.callable_count
            ? p.c.linkage.callables[arithmetic_callable].symbol.bytes : NULL;
        CHECK(span && symbol && records[record].start == (size_t)(span - text)
            && records[record].end == (size_t)(span - text) + strlen(operation)
            && records[record].symbol_length == strlen(symbol)
            && !memcmp(records[record].symbol, symbol, records[record].symbol_length)
            && records[record].kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_ARITHMETIC);
        if (compound && span)
            printf("%s arithmetic rank=%zu span=%zu..%zu image=%zu\n", calculator ? "F" : "B05", record + 1,
                (size_t)(span - text), (size_t)(span - text) + strlen(operation),
                p.n.failure_sites[site].owner);
    }
    if (compound) {
        const SolMirMaterialization *m = &p.c.materialization;
        const SolMirOperations *o = &p.c.operations;
        size_t image_id = p.c.linkage.callables[p.n.entries[0].callable].instance;
        CHECK(image_id < m->image_count);
        if (image_id >= m->image_count) goto done;
        const SolMirMaterializedImage *image = &m->images[image_id];
        CHECK((calculator || (image->blocks.count == m->block_count && image->values.count == m->value_count))
            && o->predicate_body_count == 2 && o->predicate_block_count == 5
            && o->predicate_value_count == 11 && o->predicate_edge_count == 4
            && o->predicate_edge_value_count == 2
            && p.l.predicate_block_count == 5 && p.l.predicate_edge_count == 4
            && output.usage.blocks == m->block_count + 5
            && output.usage.values == m->value_count + 11
            && output.usage.edges == m->edge_count + 4);
        SolMirLinkageDigest digest = {0};
        CHECK(sol_mir_linkage_test_sha256(output.bytes.bytes, output.bytes.count, &digest));
        printf("%s entry image blocks=%zu values=%zu total edges=%zu; predicate blocks=%zu values=%zu edges=%zu; usage blocks=%zu values=%zu edges=%zu nodes=%zu; sha256=",
            calculator ? "F" : "B05",
            image->blocks.count, image->values.count, m->edge_count,
            o->predicate_block_count, o->predicate_value_count, o->predicate_edge_count,
            output.usage.blocks, output.usage.values, output.usage.edges, output.usage.generated_nodes);
        for (size_t i = 0; i < sizeof digest.bytes; ++i) printf("%02x", digest.bytes[i]);
        printf("\n");
        baseline = output;
        sol_wasm_scalar_output_init(&output);
        SolWasmScalarLimits limits = sol_wasm_scalar_default_limits();
        request.limits = &limits;
#define B05_LIMIT(field, measured) do { \
    size_t value = (measured); \
    CHECK(value > 1); \
    limits = sol_wasm_scalar_default_limits(); limits.field = value; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&output.usage, &baseline.usage) && output.bytes.count == baseline.bytes.count \
        && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count)); \
    sol_wasm_scalar_output_free(&output); limits.field = value - 1; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED \
        && output_zero(&output)); \
    limits.field = value; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&output.usage, &baseline.usage) && output.bytes.count == baseline.bytes.count \
        && !memcmp(output.bytes.bytes, baseline.bytes.bytes, baseline.bytes.count)); \
    sol_wasm_scalar_output_free(&output); \
    printf("%s " #field " exact=%zu rejected=%zu recovered\n", calculator ? "F" : "B05", value, value - 1); \
} while (0)
        B05_LIMIT(max_blocks, baseline.usage.blocks);
        B05_LIMIT(max_values, baseline.usage.values);
        B05_LIMIT(max_edges, baseline.usage.edges);
        B05_LIMIT(max_generated_nodes, baseline.usage.generated_nodes);
#undef B05_LIMIT
        goto done;
    }
    size_t blocks = output.usage.blocks;
    CHECK(p.c.operations.predicate_body_count == 2 && p.c.operations.predicate_block_count == 2
        && p.c.operations.predicate_value_count == 6
        && blocks == p.c.materialization.block_count + 2
        && output.usage.values == p.c.materialization.value_count + 6);
    sol_wasm_scalar_output_free(&output);
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits();
    request.limits = &limits; limits.max_blocks = blocks;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    limits.max_blocks = blocks - 1;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &d)
        == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
done:
    sol_wasm_scalar_output_free(&baseline); sol_wasm_scalar_output_free(&output); pipeline_free(&p); sol_diagnostics_free(&d);
    sol_validated_ir_free(validated); sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source); free(directory);
}

static void test_scalar_composed(bool helper) {
    test_scalar_composed_case(helper ? 1 : 0);
    if (!helper) { test_scalar_composed_case(2); test_scalar_composed_case(3); }
}

typedef struct {
    const SolMir *entry;
    SolIrCallableId quote, leaf;
    char sequence[32];
    size_t count;
} ScalarPhaseTrace;

static void scalar_phase_trace(void *context, const SolMirTraceEvent *event) {
    ScalarPhaseTrace *trace = context;
    char mark = 0;
    if (event->kind == SOL_MIR_TRACE_CALL && event->call_depth > 1) {
        mark = event->callable == trace->quote ? 'Q' : event->callable == trace->leaf ? 'D' : '?';
    } else if (event->kind == SOL_MIR_TRACE_TERMINATOR) {
        if (event->terminator_kind == SOL_MIR_TERM_RESUME_FAILURE) mark = 'r';
        if (event->terminator_kind == SOL_MIR_TERM_CHECK_CONTRACT)
            mark = event->callable != trace->entry->callable ? '?'
                : event->block == trace->entry->entry ? 'P'
                : event->block == trace->entry->contract_epilogue ? 'E' : '?';
    } else if (event->kind == SOL_MIR_TRACE_INSTRUCTION
        && event->instruction_kind == SOL_MIR_INST_CAPTURE_SNAPSHOT) mark = 'C';
    if (mark) {
        if (trace->count + 1 < sizeof trace->sequence) trace->sequence[trace->count] = mark;
        ++trace->count;
    }
}

static void scalar_balance_cleanup(const Pipeline *p) {
    const SolMirMaterialization *m = &p->c.materialization;
    const SolMirOperations *o = &p->c.operations;
    CHECK(o->snapshot_count == 1 && m->image_count == 1 && p->n.call_count == 0);
    if (o->snapshot_count != 1 || m->image_count != 1) return;
    const SolMirOperationSnapshotPlan *snap = &o->snapshots[0];
    const SolMirMaterializedImage *image = &m->images[snap->image];
    const SolMirMaterializedTerminator *pre = &m->blocks[image->entry].terminator;
    const SolMirMaterializedTerminator *post = &m->blocks[image->contract_epilogue].terminator;
    CHECK(pre->kind == SOL_MIR_TERM_CHECK_CONTRACT && post->kind == SOL_MIR_TERM_CHECK_CONTRACT);
    CHECK(m->edges[pre->satisfied_edge].block == image->contract_body
        && m->instructions[snap->instruction].kind == SOL_MIR_INST_CAPTURE_SNAPSHOT
        && m->instructions[snap->instruction].block == image->contract_body
        && m->locals[snap->local].ordinal == 0);
    size_t add, site;
    if (!failure_for_callable(p, p->n.entries[0].callable, SOL_MIR_OPERATION_I64_ADD, &add, &site)) {
        CHECK(false); return;
    }
    size_t captures = 0, drops = 0;
    for (size_t i = 0; i < m->instruction_count; ++i)
        captures += m->instructions[i].kind == SOL_MIR_INST_CAPTURE_SNAPSHOT;
    CHECK(captures == 1);
    for (size_t i = 0; i < p->q.event_count; ++i) {
        const SolMirRuntimeCleanupEvent *event = &p->q.events[i];
        if (event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION) continue;
        for (size_t j = 0; j < event->transitions.count; ++j) {
            const SolMirRuntimeCleanupTransition *t = &p->q.transitions[event->transitions.offset + j];
            size_t found = 0;
            bool expected = event->kind == SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION
                && event->operation == add && t->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE;
            expected |= event->kind == SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
                && (event->block == m->edges[post->satisfied_edge].block
                    || event->block == m->edges[post->violation_edge].block
                    || event->block == m->edges[post->failure_edge].block);
            for (size_t a = 0; a < t->actions.count; ++a) {
                size_t id = t->actions.offset + a;
                const SolMirRuntimeCleanupAction *action = &p->q.actions[id];
                if (action->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_SNAPSHOT) continue;
                CHECK(action->target == 0 && action->recipe == snap->recipe
                    && action->flags == 0 && action->drop_path == SOL_MIR_RUNTIME_NONE
                    && event->owner == snap->image && t->event == i);
                printf("SC balance drop: capture=%zu event=%zu block=%zu transition=%zu action=%zu\n",
                    snap->instruction, i, event->block, event->transitions.offset + j, id);
                ++found;
            }
            CHECK(found == (expected ? 1u : 0u));
            drops += found;
        }
    }
    CHECK(drops == 4);
}

static void test_scalar_contract_cfg(bool balance) {
    static const ScalarPairCase quote_rows[] = {{0, 0, 0, 13}, {INT64_MAX, 0, 0, 2},
        {20, 0, 0, 3}, {20, 1, 0, 14}, {8, 2, 0, 14}, {20, 2, 15, 0}};
    static const ScalarPairCase balance_rows[] = {{-1, 0, 0, 13}, {INT64_MAX, 1, 0, 2},
        {50, -2, 0, 14}, {100, 1, 0, 14}, {20, -20, 0, 0}, {80, 10, 90, 0}};
    const char *quote_spans[] = {"total > 0 && (hours == 0 || hours <= total", "total + 1",
        "total / hours", "result >= 10 && result != total", "result >= 10 && result != total", NULL};
    const char *balance_spans[] = {"adjustment != 0 && (balance >= 0 || adjustment > 0",
        "balance + adjustment", "if result == 0 { true } else { result >= old(balance) && !(result > 100) }",
        "if result == 0 { true } else { result >= old(balance) && !(result > 100) }", NULL, NULL};
    const char *quote_trace[] = {"P", "P", "PQDrr", "PE", "PQDE", "PQDE"};
    const char *balance_trace[] = {"P", "PC", "PCE", "PCE", "PCE", "PCE"};
    const ScalarPairCase *rows = balance ? balance_rows : quote_rows;
    const char *label = balance ? "balance" : "quote";
    char directory[512];
    snprintf(directory, sizeof directory, "%s/tests/emit_wasm_cli/scalar_contract_%s", SOL_TEST_SOURCE_DIR, label);
    Fixture f; Pipeline p; SolWasmScalarOutput first, out;
    fixture_init(&f); pipeline_init(&p); sol_wasm_scalar_output_init(&first); sol_wasm_scalar_output_init(&out);
    bool ready = fixture_load(&f, directory) && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(ready);
    if (!ready) goto done;
    SolIrCallableId launch = named(&f.ir, "launch");
    const SolMir *mir = NULL;
    CHECK(helper_panic_provider(&p, launch, &mir) == SOL_MIR_CALLEE_FOUND && mir);
    if (!mir) goto done;
    if (balance) scalar_balance_cleanup(&p);
    else CHECK(p.n.call_count == 2 && scalar_failure_all_call_cleanup(&p));
    SolWasmScalarBuildRequest build = {&p.l, directory, NULL};
    size_t before = sol_wasm_scalar_test_allocation_attempts();
    SolWasmScalarResult status = sol_wasm_scalar_build_scalar(&build, &first, &f.d);
    size_t allocations = sol_wasm_scalar_test_allocation_attempts() - before;
    CHECK(status == SOL_WASM_SCALAR_OK);
    if (status != SOL_WASM_SCALAR_OK) goto done;
    CHECK(first.usage.blocks == p.c.materialization.block_count + p.c.operations.predicate_block_count
        && first.usage.edges == p.c.materialization.edge_count + p.c.operations.predicate_edge_count
        && first.usage.values == p.c.materialization.value_count + p.c.operations.predicate_value_count);
    SolMirLinkageDigest digest = {0};
    CHECK(sol_mir_linkage_test_sha256(first.bytes.bytes, first.bytes.count, &digest));
    printf("SC %s Wasm sha256=", label);
    for (size_t i = 0; i < sizeof digest.bytes; ++i) printf("%02x", digest.bytes[i]);
    printf("\n");
    int32_t sites[6] = {0};
    CHECK(invoke_pair_matrix(&first.bytes, p.n.entries[0].symbol.bytes, rows, 6, sites));
    Provenance records[32]; size_t count = 0;
    CHECK(provenance_decode(&first.bytes, records, 32, &count));
    for (size_t i = 0; i < 6; ++i) {
        const char *needle = (balance ? balance_spans : quote_spans)[i];
        SolInterpreterValue args[] = {{.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = rows[i].left},
            {.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = rows[i].right}};
        ScalarPhaseTrace trace = {.entry = mir, .quote = named(&f.ir, "quote"), .leaf = named(&f.ir, "per_hour")};
        SolMirEvaluateRequest request = {.ir = &f.ir, .entry = mir, .arguments = args, .argument_count = 2,
            .contracts = SOL_INTERPRETER_CONTRACTS_CHECK,
            .callee_provider = helper_panic_provider, .callee_context = &p,
            .limits = {.steps = 100000, .call_depth = 64, .value_nodes = 100000, .text_bytes = 100000, .host_calls = 1000},
            .trace_events = 4096, .trace_observer = scalar_phase_trace, .trace_context = &trace};
        SolMirEvaluateResult result; sol_mir_evaluate_result_init(&result);
        bool ok = sol_mir_evaluate(&request, &result);
        printf("SC %s %" PRId64 ",%" PRId64 " Wasm=%" PRId64 "/%d/%d MIR=%d trace=%s span=%zu:%zu\n",
            label, rows[i].left, rows[i].right, rows[i].value, rows[i].code, sites[i],
            (int)result.diagnostic.code, trace.sequence, result.diagnostic.span.start, result.diagnostic.span.end);
        CHECK(!result.trace_truncated && !strcmp(trace.sequence, (balance ? balance_trace : quote_trace)[i]));
        if (needle) {
            SolInterpreterCode code = rows[i].code == 13 ? SOL_INTERPRETER_REQUIRE_VIOLATION
                : rows[i].code == 14 ? SOL_INTERPRETER_ENSURE_VIOLATION
                : rows[i].code == 2 ? SOL_INTERPRETER_INTEGER_OVERFLOW : SOL_INTERPRETER_DIVISION_BY_ZERO;
            const char *at = strstr(f.ir.source_bytes, needle);
            CHECK(!ok && result.diagnostic.code == code && at);
            if (at) {
                size_t start = (size_t)(at - f.ir.source_bytes), end = start + strlen(needle);
                CHECK(result.diagnostic.span.start == start && result.diagnostic.span.end == end);
                CHECK(sites[i] > 0 && (size_t)sites[i] <= count);
                if (sites[i] > 0 && (size_t)sites[i] <= count) {
                    const Provenance *record = &records[(size_t)sites[i] - 1];
                    SolMirRuntimeFailureOriginKind kind = rows[i].code >= 13
                        ? SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_RESULT : SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_ARITHMETIC;
                    CHECK(record->tag == 3 && record->kind == kind && record->start == start && record->end == end);
                    size_t joins = 0;
                    for (size_t j = 0; j < p.n.failure_site_count; ++j) {
                        const SolMirRuntimeFailureSite *site = &p.n.failure_sites[j];
                        size_t rank;
                        bool (*join)(const Pipeline *, const Provenance *, size_t, size_t, size_t *) =
                            rows[i].code >= 13 ? failure_record : failure_record_for_site;
                        if (site->origin_kind == kind && site->source.start == start && site->source.end == end
                            && join(&p, records, count, j, &rank) && rank + 1 == (size_t)sites[i])
                            ++joins;
                    }
                    CHECK(joins == 1);
                }
            }
        } else CHECK(ok && sites[i] == 0 && result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == rows[i].value);
        sol_mir_evaluate_result_free(&result);
    }
    SolWasmScalarLimits limits;
    build.limits = &limits;
#define SC_LIMIT(field, measured) do { \
    limits = sol_wasm_scalar_default_limits(); limits.field = first.usage.measured; \
    CHECK(limits.field > 1 && sol_wasm_scalar_build_scalar(&build, &out, &f.d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&first.usage, &out.usage) && out.bytes.count == first.bytes.count \
        && !memcmp(out.bytes.bytes, first.bytes.bytes, first.bytes.count)); \
    sol_wasm_scalar_output_free(&out); --limits.field; \
    CHECK(sol_wasm_scalar_build_scalar(&build, &out, &f.d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED \
        && output_zero(&out)); \
    printf("SC %s %s exact=%zu one-below=%zu\n", label, #field, first.usage.measured, limits.field); \
} while (0)
    SC_LIMIT(max_blocks, blocks); SC_LIMIT(max_edges, edges); SC_LIMIT(max_values, values);
    SC_LIMIT(max_locals, locals); SC_LIMIT(max_generated_nodes, generated_nodes);
    SC_LIMIT(max_scratch_bytes, scratch_bytes); SC_LIMIT(max_work_bytes, work_bytes);
    SC_LIMIT(max_output_bytes, output_bytes);
#undef SC_LIMIT
    build.limits = NULL;
    CHECK(allocations > 1);
    sol_wasm_scalar_test_fail_allocation_after(sol_wasm_scalar_test_allocation_attempts() + allocations - 1);
    CHECK(sol_wasm_scalar_build_scalar(&build, &out, &f.d) == SOL_WASM_SCALAR_ALLOCATION_FAILED
        && output_zero(&out));
    sol_wasm_scalar_test_fail_allocation_after(0);
    CHECK(sol_wasm_scalar_build_scalar(&build, &out, &f.d) == SOL_WASM_SCALAR_OK
        && out.bytes.count == first.bytes.count && !memcmp(out.bytes.bytes, first.bytes.bytes, first.bytes.count));
done:
    sol_wasm_scalar_output_free(&first); sol_wasm_scalar_output_free(&out); pipeline_free(&p); fixture_free(&f);
}

static void test_scalar_entry_input(size_t arity) {
    Pipeline p;
    SolDiagnostics d;
    SolWasmScalarOutput output;
    SolWasmRepresentedOutput represented;
    SolCompilationSession *session = NULL;
    SolValidatedIr *validated = NULL;
    char *directory = NULL, *source = NULL;
    pipeline_init(&p);
    sol_diagnostics_init(&d);
    sol_wasm_scalar_output_init(&output);
    sol_wasm_represented_output_init(&represented);
    CHECK(test_artifact_parent());
    directory = test_artifact_root("input");
    source = directory ? joined_path(directory, "main.sol") : NULL;
    CHECK(directory && source);
    if (!directory || !source) goto done;
    FILE *file = fopen(source, "w");
    CHECK(file != NULL);
    if (!file) goto done;
    int written = fprintf(file, "module example.input\n@entry\n%s\n", arity == 1
        ? "public function launch(n: Int64) -> Int64 effects { pure } { return n }"
        : "public function launch(left: Int64, right: Int64) -> Int64 effects { pure } { return left - right }");
    int closed = fclose(file);
    CHECK(written > 0 && closed == 0);
    if (written <= 0 || closed != 0) goto done;
    session = sol_compilation_create();
    CHECK(session != NULL);
    if (!session) goto done;
    SolCompilationOutcome outcome = sol_compilation_compile_wasm_path(session, directory);
    CHECK(outcome == SOL_COMPILATION_SUCCEEDED);
    if (outcome != SOL_COMPILATION_SUCCEEDED) goto done;
    outcome = sol_compilation_take_ir(session, &validated);
    CHECK(outcome == SOL_COMPILATION_SUCCEEDED && validated);
    if (outcome != SOL_COMPILATION_SUCCEEDED || !validated) goto done;
    SolEntrypointView entry;
    CHECK(sol_validated_ir_entrypoint(validated, &entry));
    if (!sol_validated_ir_entrypoint(validated, &entry)) goto done;
    SolEntrypointParameterView sentinel = {123, "sentinel-name", "sentinel-capability"};
    for (size_t i = 0; i < arity; ++i)
        CHECK(!sol_validated_ir_entrypoint_parameter_at(validated, i, &sentinel)
            && sentinel.capability_definition == 123 && !strcmp(sentinel.name, "sentinel-name")
            && !strcmp(sentinel.capability, "sentinel-capability"));
    SolHostRegistry *registry = sol_host_registry_create(validated);
    CHECK(registry == NULL);
    sol_host_registry_free(registry);
    SolInterpreterValue argument[2];
    for (size_t i = 0; i < arity; ++i) {
        sol_interpreter_value_init(&argument[i]);
        CHECK(sol_interpreter_value_int64(&argument[i], 42));
    }
    SolInterpreterRequest request = {.ir = &validated->ir, .callable = entry.callable,
        .definition = SOL_IR_NONE, .arguments = argument, .argument_count = arity};
    SolInterpreterResult result;
    CHECK(!sol_interpret(&request, &result)
        && result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    sol_interpreter_result_free(&result);
    CHECK(!sol_validated_ir_interpret(validated, &request, &result)
        && result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    sol_interpreter_result_free(&result);
    CHECK(!sol_validated_ir_interpret_entrypoint(validated, NULL, &request, &result)
        && result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST
        && !strcmp(result.diagnostic.message, "scalar Wasm entry cannot be interpreted"));
    sol_interpreter_result_free(&result);
    for (size_t i = 0; i < arity; ++i) sol_interpreter_value_free(&argument[i]);
    bool built = pipeline_build_ir(&validated->ir, &d, &p, entry.callable,
        SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(built);
    if (!built) goto done;
    CHECK(p.n.entry_count == 1 && p.n.entries[0].signature < p.n.signature_count);
    if (p.n.entry_count != 1 || p.n.entries[0].signature >= p.n.signature_count) goto done;
    CHECK(sol_mir_runtime_signature_is_owned_i64_scalars(&p.n,
        &p.n.signatures[p.n.entries[0].signature]));
    const SolMirRuntimeSignature *signature = &p.n.signatures[p.n.entries[0].signature];
    CHECK(signature->slots.count == arity);
    for (size_t i = 0; i < signature->slots.count; ++i)
        CHECK(p.n.signature_slots[signature->slots.offset + i].formal == i);
    CHECK(p.a.entry_root_count == 0 && p.a.requirement_count == 0
        && p.a.usage.grants == 0 && p.l.import_count == 0);
    SolWasmScalarBuildRequest request_wasm = {&p.l, directory, NULL};
    SolWasmScalarResult scalar = sol_wasm_scalar_build_scalar(&request_wasm, &output, &d);
    CHECK(scalar == SOL_WASM_SCALAR_OK);
    if (scalar != SOL_WASM_SCALAR_OK) goto done;
    if (arity == 2) CHECK(invoke_two_inputs(&output.bytes, p.n.entries[0].symbol.bytes));
    size_t locals = output.usage.locals, nodes = output.usage.generated_nodes;
    CHECK(locals > 1 && nodes > 1);
    sol_wasm_scalar_output_free(&output);
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits();
    request_wasm.limits = &limits;
    limits.max_locals = locals;
    CHECK(sol_wasm_scalar_build_scalar(&request_wasm, &output, &d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    limits.max_locals = locals - 1;
    CHECK(sol_wasm_scalar_build_scalar(&request_wasm, &output, &d)
        == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
    sol_wasm_scalar_output_free(&output);
    limits = sol_wasm_scalar_default_limits();
    limits.max_generated_nodes = nodes;
    CHECK(sol_wasm_scalar_build_scalar(&request_wasm, &output, &d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    limits.max_generated_nodes = nodes - 1;
    CHECK(sol_wasm_scalar_build_scalar(&request_wasm, &output, &d)
        == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
    SolWasmRepresentedBuildRequest rr = {&p.l, directory, NULL};
    CHECK(sol_wasm_represented_build(&rr, &represented, &d)
        == SOL_WASM_REPRESENTED_OK
        && represented.bytes.bytes != NULL && represented.bytes.count > 0
        && sol_wasm_represented_validate(&represented.bytes) == SOL_WASM_REPRESENTED_OK);
done:
    sol_wasm_represented_output_free(&represented);
    sol_wasm_scalar_output_free(&output);
    pipeline_free(&p);
    sol_diagnostics_free(&d);
    sol_validated_ir_free(validated);
    sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source);
    free(directory);
}
typedef struct { size_t paid; SolMirTraceEvent last; } ScalarLoopTrace;
static void scalar_loop_trace(void *context, const SolMirTraceEvent *event) {
    ScalarLoopTrace *trace = context;
    if (event->kind == SOL_MIR_TRACE_INSTRUCTION || event->kind == SOL_MIR_TRACE_TERMINATOR) {
        ++trace->paid;
        trace->last = *event;
        printf("SL MIR ordinal=%zu block=%zu instruction=%zu kind=%d term=%d span=%zu:%zu\n",
            event->ordinal, event->block, event->instruction, (int)event->instruction_kind,
            (int)event->terminator_kind, event->span.start, event->span.end);
    }
}

static void test_scalar_metered_loop(void) {
    static const char text[] = "module conformance.scalar_counted_loop\n\n@entry\n"
        "public function launch(count: Int64) -> Int64 effects { pure } {\n"
        "    var current = 0\n"
        "    while current < count decreases { count - current } {\n"
        "        current += 1\n"
        "    }\n"
        "    return 42 / count\n}\n";
    Pipeline p; SolDiagnostics d; SolWasmScalarOutput first, out;
    SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
    CHECK(test_artifact_parent());
    char *directory = test_artifact_root("scalar-loop"), *source = NULL;
    pipeline_init(&p); sol_diagnostics_init(&d);
    sol_wasm_scalar_output_init(&first); sol_wasm_scalar_output_init(&out);
    CHECK(directory != NULL);
    if (!directory) goto done;
    source = joined_path(directory, "main.sol");
    CHECK(source != NULL);
    if (!source) goto done;
    FILE *file = fopen(source, "wb");
    CHECK(file != NULL);
    if (!file) goto done;
    bool written = fwrite(text, 1, sizeof text - 1, file) == sizeof text - 1;
    CHECK(fclose(file) == 0 && written);
    if (!written) goto done;
    session = sol_compilation_create();
    CHECK(session != NULL);
    if (!session) goto done;
    CHECK(sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED);
    if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED || !validated) {
        CHECK(false); goto done;
    }
    SolEntrypointView entry;
    if (!sol_validated_ir_entrypoint(validated, &entry)
        || !pipeline_build_ir(&validated->ir, &d, &p, entry.callable, SOL_MIR_PROGRAM_ROOT_ENTRY)) {
        CHECK(false); goto done;
    }
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    if (sol_wasm_scalar_build_metered(&request, 60, &first, &d) != SOL_WASM_SCALAR_OK) {
        CHECK(false); goto done;
    }
    CHECK(sol_wasm_scalar_build_metered(&request, 60, &out, &d) == SOL_WASM_SCALAR_OK
        && out.bytes.count == first.bytes.count
        && !memcmp(out.bytes.bytes, first.bytes.bytes, first.bytes.count)
        && usage_equal(&out.usage, &first.usage));
    CHECK(export_shape(&first.bytes, p.n.entries[0].symbol.bytes));
    sol_wasm_scalar_output_free(&out);
    if (p.l.image_instruction_count > 13) {
        size_t saved = p.l.image_instructions[13].step_failure_site;
        p.l.image_instructions[13].step_failure_site = SOL_MIR_RUNTIME_NONE;
        CHECK(sol_wasm_scalar_build_metered(&request, 60, &out, &d)
            == SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE && output_zero(&out));
        p.l.image_instructions[13].step_failure_site = saved;
        CHECK(sol_wasm_scalar_build_metered(&request, 60, &out, &d) == SOL_WASM_SCALAR_OK);
        sol_wasm_scalar_output_free(&out);
    }
    Provenance records[256]; size_t record_count = 0;
    CHECK(provenance_decode(&first.bytes, records, 256, &record_count));
    for (size_t i = 0; i < p.l.image_instruction_count; ++i) {
        const SolMirRuntimeLoweredImageInstruction *row = &p.l.image_instructions[i];
        const SolMirRuntimeFailureSite *site = &p.n.failure_sites[row->step_failure_site];
        const SolMirRuntimeCleanupEvent *event = &p.q.events[row->step_cleanup_event];
        const SolMirRuntimeCleanupTransition *failure = &p.q.transitions[event->transitions.offset + 1];
        printf("SL P36 instruction=%zu block=%zu kind=%d site=%zu span=%zu:%zu event=%zu actions=%zu\n",
            i, row->block, (int)p.c.materialization.instructions[i].kind, row->step_failure_site,
            site->source.start, site->source.end, row->step_cleanup_event, failure->actions.count);
        for (size_t j = 0; j < failure->actions.count; ++j) {
            const SolMirRuntimeCleanupAction *a = &p.q.actions[failure->actions.offset + j];
            printf("SL cleanup %zu kind=%d target=%zu flags=%u\n", j, (int)a->kind, a->target, a->flags);
        }
    }
    for (size_t i = 0; i < p.l.image_terminator_count; ++i) {
        const SolMirRuntimeLoweredImageTerminator *row = &p.l.image_terminators[i];
        const SolMirRuntimeFailureSite *site = &p.n.failure_sites[row->step_failure_site];
        const SolMirRuntimeCleanupEvent *event = &p.q.events[row->step_cleanup_event];
        const SolMirRuntimeCleanupTransition *failure = &p.q.transitions[event->transitions.offset + 1];
        printf("SL P36 terminator block=%zu kind=%d site=%zu span=%zu:%zu event=%zu actions=%zu\n",
            i, (int)p.c.materialization.blocks[i].terminator.kind, row->step_failure_site,
            site->source.start, site->source.end, row->step_cleanup_event, failure->actions.count);
        for (size_t j = 0; j < failure->actions.count; ++j) {
            const SolMirRuntimeCleanupAction *a = &p.q.actions[failure->actions.offset + j];
            printf("SL cleanup %zu kind=%d target=%zu flags=%u\n", j, (int)a->kind, a->target, a->flags);
        }
    }
    for (size_t i = 0; i < record_count; ++i)
        printf("SL record=%zu tag=%u kind=%u span=%u:%u ordinal=%u\n", i + 1,
            records[i].tag, records[i].kind, records[i].start, records[i].end, records[i].ordinal);
    CHECK(record_count >= 36 && p.l.image_instruction_count > 22 && p.l.image_terminator_count > 3);
    if (record_count >= 36 && p.l.image_instruction_count > 22 && p.l.image_terminator_count > 3) {
        const SolMirRuntimeFailureSite *increment = &p.n.failure_sites[p.l.image_instructions[13].step_failure_site];
        const SolMirRuntimeFailureSite *division = &p.n.failure_sites[p.l.image_instructions[22].step_failure_site];
        const SolMirRuntimeFailureSite *arithmetic = &p.n.failure_sites[p.l.image_instructions[22].failure_site];
        const SolMirRuntimeFailureSite *ret = &p.n.failure_sites[p.l.image_terminators[3].step_failure_site];
        CHECK(p.c.materialization.instructions[13].kind == SOL_MIR_INST_COMPOUND_UPDATE
            && p.c.materialization.instructions[22].kind == SOL_MIR_INST_BINARY
            && p.c.materialization.blocks[3].terminator.kind == SOL_MIR_TERM_RETURN);
        CHECK(records[22].kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP
            && records[22].start == increment->source.start && records[22].end == increment->source.end
            && records[22].ordinal == 15
            && records[22].start == (size_t)(strstr(text, "current += 1") - text));
        CHECK(records[35].kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP
            && records[35].start == division->source.start && records[35].end == division->source.end
            && records[35].start == (size_t)(strstr(text, "42 / count") - text)
            && records[34].start == arithmetic->source.start && records[34].end == arithmetic->source.end
            && records[34].kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_ARITHMETIC);
        CHECK(records[32].kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP
            && records[32].start == ret->source.start && records[32].end == ret->source.end
            && records[32].start == (size_t)(strstr(text, "return 42 / count") - text));
    }
    printf("SL quota functions=%zu blocks=%zu edges=%zu values=%zu locals=%zu nodes=%zu records=%zu work=%zu scratch=%zu owned=%zu output=%zu\n",
        first.usage.functions, first.usage.blocks, first.usage.edges, first.usage.values,
        first.usage.locals, first.usage.generated_nodes, first.usage.provenance_records,
        first.usage.work_bytes, first.usage.scratch_bytes, first.usage.owned_bytes, first.usage.output_bytes);
    const SolMir *mir = &p.c.materialization.images[0].topology;
    const size_t caps[] = {14, 15, 36, 37, 60};
    for (size_t i = 0; i < sizeof caps / sizeof *caps; ++i) {
        ScalarLoopTrace trace = {0};
        SolInterpreterValue argument = {.kind = SOL_INTERPRETER_VALUE_INT64,
            .as.integer = caps[i] <= 15 ? 0 : caps[i] == 60 ? 1000 : 1};
        SolMirEvaluateRequest mr = {.ir = &validated->ir, .entry = mir, .arguments = &argument,
            .argument_count = 1, .limits = {.steps = caps[i], .call_depth = 64,
                .value_nodes = 100000, .text_bytes = 100000, .host_calls = 1000},
            .trace_events = 256,
            .trace_observer = scalar_loop_trace, .trace_context = &trace};
        SolMirEvaluateResult result; sol_mir_evaluate_result_init(&result);
        bool ok = sol_mir_evaluate(&mr, &result);
        printf("SL MIR cap=%zu arg=%" PRId64 " ok=%d code=%d span=%zu:%zu used=%zu\n",
            caps[i], argument.as.integer, ok, (int)result.diagnostic.code,
            result.diagnostic.span.start, result.diagnostic.span.end, result.used.steps);
        CHECK(caps[i] == 37 ? ok && result.value.as.integer == 42
            : !ok && result.diagnostic.code == (caps[i] == 15
                ? SOL_INTERPRETER_DIVISION_BY_ZERO : SOL_INTERPRETER_STEP_LIMIT));
        CHECK(trace.paid == caps[i]);
        if (caps[i] == 14 || caps[i] == 15 || caps[i] == 36 || caps[i] == 60) {
            size_t last = caps[i] == 14 ? 21 : caps[i] == 15 ? 22 : caps[i] == 36 ? 28 : 12;
            CHECK(trace.last.kind == SOL_MIR_TRACE_INSTRUCTION && trace.last.instruction == last);
        } else CHECK(trace.last.kind == SOL_MIR_TRACE_TERMINATOR
            && trace.last.terminator_kind == SOL_MIR_TERM_RETURN);
        if (!ok && record_count >= 36) {
            size_t record = caps[i] == 14 ? 35 : caps[i] == 15 ? 34 : caps[i] == 36 ? 32 : 22;
            CHECK(result.diagnostic.span.start == records[record].start
                && result.diagnostic.span.end == records[record].end);
        }
        sol_mir_evaluate_result_free(&result);
    }
    SolWasmScalarUsage measured = first.usage;
#define METER_LIMIT(field, value) do { \
    SolWasmScalarLimits limit = sol_wasm_scalar_default_limits(); limit.field = (value); \
    request.limits = &limit; \
    CHECK((value) > 1 && sol_wasm_scalar_build_metered(&request, 60, &out, &d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&out.usage, &measured)); \
    sol_wasm_scalar_output_free(&out); --limit.field; \
    CHECK(sol_wasm_scalar_build_metered(&request, 60, &out, &d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED \
        && output_zero(&out)); sol_wasm_scalar_output_free(&out); \
    ++limit.field; \
    CHECK(sol_wasm_scalar_build_metered(&request, 60, &out, &d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&out.usage, &measured)); sol_wasm_scalar_output_free(&out); \
} while (0)
    METER_LIMIT(max_functions, measured.functions);
    METER_LIMIT(max_blocks, measured.blocks);
    METER_LIMIT(max_edges, measured.edges);
    METER_LIMIT(max_values, measured.values);
    METER_LIMIT(max_locals, measured.locals);
    METER_LIMIT(max_generated_nodes, measured.generated_nodes);
    METER_LIMIT(max_provenance_records, measured.provenance_records);
    METER_LIMIT(max_work_bytes, measured.work_bytes);
    METER_LIMIT(max_scratch_bytes, measured.scratch_bytes);
    METER_LIMIT(max_owned_bytes, measured.owned_bytes);
    METER_LIMIT(max_output_bytes, measured.output_bytes);
#undef METER_LIMIT
done:
    sol_wasm_scalar_output_free(&first); sol_wasm_scalar_output_free(&out);
    pipeline_free(&p); sol_diagnostics_free(&d); sol_validated_ir_free(validated);
    sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source); free(directory);
}

typedef struct { size_t calls, resumes, returns, peak; } ScalarRecursionTrace;
static void scalar_recursion_trace(void *context, const SolMirTraceEvent *event) {
    ScalarRecursionTrace *trace = context;
    if (event->kind == SOL_MIR_TRACE_CALL) ++trace->calls;
    if (event->kind == SOL_MIR_TRACE_RETURN) ++trace->returns;
    if (event->kind == SOL_MIR_TRACE_TERMINATOR
        && event->terminator_kind == SOL_MIR_TERM_RESUME_FAILURE) ++trace->resumes;
    if (event->call_depth > trace->peak) trace->peak = event->call_depth;
}

static void test_direct_recursion_mir(const char *name, bool mutual) {
    char directory[512];
    snprintf(directory, sizeof directory, "%s/tests/emit_wasm_cli/scalar_recursive_%s",
        SOL_TEST_SOURCE_DIR, name);
    Fixture f; Pipeline p; fixture_init(&f); pipeline_init(&p);
    bool ready = fixture_load(&f, directory) && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(ready);
    if (!ready) goto done_direct_mir;
    const SolMir *mir = NULL;
    CHECK(helper_panic_provider(&p, named(&f.ir, "launch"), &mir) == SOL_MIR_CALLEE_FOUND && mir);
    const int64_t entry_inputs[] = {7, 8, INT64_MIN + 7, 3};
    const int64_t mutual_inputs[] = {4, 5, 6, 3};
    const int64_t entry_values[] = {128, 0, 0, 8};
    const int64_t mutual_values[] = {40, 0, 0, 41};
    const char *needles[] = {mutual ? "leaf()" : "launch(n - 1)",
        mutual ? "even(n - 1, !value)" : "n - 1"};
    const char *base = f.ir.source_bytes;
    const char *start = mutual ? strstr(base, "public function odd") : base;
    const char *locations[] = {start ? strstr(start, needles[0]) : NULL, strstr(base, needles[1])};
    CHECK(locations[0] && locations[1]);
    for (size_t i = 0; mir && locations[0] && locations[1] && i < 4; ++i) {
        int64_t input = mutual ? mutual_inputs[i] : entry_inputs[i];
        SolInterpreterValue argument = {.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = input};
        ScalarRecursionTrace trace = {0};
        SolMirEvaluateRequest request = {.ir = &f.ir, .entry = mir, .arguments = &argument,
            .argument_count = 1, .callee_provider = helper_panic_provider, .callee_context = &p,
            .limits = {.steps = 100000, .call_depth = 8, .value_nodes = 100000,
                .text_bytes = 100000, .host_calls = 1000}, .trace_events = 100000,
            .trace_observer = scalar_recursion_trace, .trace_context = &trace};
        SolMirEvaluateResult result; sol_mir_evaluate_result_init(&result);
        bool ok = sol_mir_evaluate(&request, &result);
        printf("SR MIR %s input=%" PRId64 " ok=%d code=%d peak=%zu calls=%zu resumes=%zu returns=%zu span=%zu:%zu\n",
            name, input, ok, (int)result.diagnostic.code, result.used.call_depth, trace.calls,
            trace.resumes, trace.returns, result.diagnostic.span.start, result.diagnostic.span.end);
        CHECK(!result.trace_truncated);
        if (i == 0 || i == 3) {
            CHECK(ok && result.value.kind == SOL_INTERPRETER_VALUE_INT64
                && result.value.as.integer == (mutual ? mutual_values[i] : entry_values[i])
                && trace.resumes == 0 && trace.calls == trace.returns
                && result.used.call_depth == (i == 0 ? 8u : (mutual ? 7u : 4u)));
        } else {
            size_t which = i - 1;
            CHECK(!ok && result.used.call_depth == 8
                && trace.calls == 8 && trace.returns == 0
                && trace.resumes == (mutual || i == 1 ? 8u : 7u)
                && result.diagnostic.code == (mutual || i == 1
                    ? SOL_INTERPRETER_CALL_DEPTH_LIMIT : SOL_INTERPRETER_INTEGER_OVERFLOW)
                && result.diagnostic.span.start == (size_t)(locations[which] - base)
                && result.diagnostic.span.end == (size_t)(locations[which] - base) + strlen(needles[which]));
        }
        sol_mir_evaluate_result_free(&result);
    }
done_direct_mir:
    pipeline_free(&p); fixture_free(&f);
}

static void test_scalar_recursion(void) {
    char directory[512];
    snprintf(directory, sizeof directory, "%s/tests/emit_wasm_cli/scalar_factorial", SOL_TEST_SOURCE_DIR);
    Fixture f; Pipeline p; SolWasmScalarOutput first, out;
    SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
    SolCompilationSession *normal_session = NULL; SolValidatedIr *normal = NULL;
    fixture_init(&f); pipeline_init(&p);
    sol_wasm_scalar_output_init(&first); sol_wasm_scalar_output_init(&out);
    session = sol_compilation_create();
    bool ready = session
        && sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED
        && sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED
        && validated
        && pipeline_build_ir(&validated->ir, &f.d, &p, named(&validated->ir, "launch"),
            SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(ready);
    if (!ready) goto done_recursion;
    SolValidatedIr *again = NULL;
    CHECK(sol_compilation_take_ir(session, &again) == SOL_COMPILATION_INVALID_ARGUMENT && !again);
    sol_compilation_free(session); session = NULL;
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    normal_session = sol_compilation_create();
    bool normal_ready = normal_session
        && sol_compilation_compile_wasm_path(normal_session, directory) == SOL_COMPILATION_SUCCEEDED
        && sol_compilation_take_ir(normal_session, &normal) == SOL_COMPILATION_SUCCEEDED
        && normal && !normal->declaration_items && !normal->declaration_item_count;
    CHECK(normal_ready);
    if (normal_ready) {
        sol_compilation_free(normal_session); normal_session = NULL;
        CHECK(sol_ir_validate(&normal->ir, &f.d));
        CHECK(sol_wasm_scalar_build_scalar(&request, &out, &f.d) == SOL_WASM_SCALAR_OK);
        sol_wasm_scalar_output_free(&out);
        printf("SR ordinary take retained no declaration items\n");
    }
    SolWasmScalarTestCallCatalogEntry rows[2]; SolWasmScalarTestCallCatalog graph;
    CHECK(sol_mir_runtime_lowered_program_validate(&p.l, NULL));
    CHECK(p.n.entry_count == 1 && p.n.import_count == 0 && p.c.materialization.image_count == 2
        && p.c.linkage.callable_count == 2 && p.n.call_count == 2);
    CHECK(sol_wasm_scalar_test_call_catalog(&request, rows, 2, &graph) == SOL_WASM_SCALAR_OK
        && graph.calls == 2 && graph.edges == 2 && graph.has_cycle);
    size_t self = SIZE_MAX, caller = SIZE_MAX;
    for (size_t i = 0; i < 2; ++i) {
        const SolMirRuntimeCall *call = &p.n.calls[i];
        bool cyclic = p.c.linkage.callables[call->internal].instance == call->image;
        if (cyclic) self = i; else caller = i;
        CHECK(rows[i].cyclic == cyclic && p.l.calls[i].entry == SOL_MIR_RUNTIME_NONE);
        const SolMirRuntimeLoweredImageTerminator *term = &p.l.image_terminators[call->block];
        const SolMirRuntimeCleanupEvent *event = &p.q.events[term->cleanup_event];
        CHECK(event->producer == SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_INVOKE
            && event->transitions.count == 2);
        for (size_t j = 0; j < event->transitions.count; ++j) {
            const SolMirRuntimeCleanupTransition *t = &p.q.transitions[event->transitions.offset + j];
            if (t->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_FAILURE) continue;
            CHECK(t->primary_failure_wins
                && t->failure_source == SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_LOCAL_OR_PENDING
                && t->failure_mask == 0x40 && t->continuation == call->failure_edge);
            size_t block = p.c.materialization.edges[call->failure_edge].block;
            const SolMirRuntimeCleanupEvent *resume = &p.q.events[p.l.image_terminators[block].cleanup_event];
            CHECK(p.c.materialization.blocks[block].terminator.kind == SOL_MIR_TERM_RESUME_FAILURE
                && resume->transitions.count == 1);
            const SolMirRuntimeCleanupTransition *r = &p.q.transitions[resume->transitions.offset];
            CHECK(r->failure_source == SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_PENDING
                && r->actions.count > 0
                && p.q.actions[r->actions.offset + r->actions.count - 1].kind
                    == SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE);
            printf("RD call=%zu event=%zu failure-edge=%zu site=%zu resume=%zu actions=%zu\n",
                i, term->cleanup_event, call->failure_edge, call->failure_site, block, r->actions.count);
        }
    }
    CHECK(self != SIZE_MAX && caller != SIZE_MAX && rows[self].callee_callable == rows[caller].callee_callable);
    CHECK(sol_wasm_scalar_build_scalar(&request, &out, &f.d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&out);
    CHECK(sol_wasm_scalar_build_scalar(&request, &first, &f.d) == SOL_WASM_SCALAR_OK);
    CHECK(sol_wasm_scalar_validate_scalar(&first.bytes) == SOL_WASM_SCALAR_OK);
    CHECK(sol_wasm_scalar_build_scalar(&request, &out, &f.d) == SOL_WASM_SCALAR_OK
        && out.bytes.count == first.bytes.count
        && !memcmp(out.bytes.bytes, first.bytes.bytes, first.bytes.count));
    sol_wasm_scalar_output_free(&out);
    Provenance records[32]; size_t count = 0, depth_rank = 0, sub_rank = 0, entry_rank = 0;
    size_t sub_instruction = 0, sub_site = 0;
    CHECK(provenance_decode(&first.bytes, records, 32, &count));
    if (self != SIZE_MAX && caller != SIZE_MAX) {
        CHECK(failure_record_for_site(&p, records, count, p.n.calls[self].failure_site, &depth_rank)
            && failure_record_for_site(&p, records, count, p.n.calls[caller].failure_site, &entry_rank)
            && failure_for_callable(&p, p.n.calls[self].internal, SOL_MIR_OPERATION_I64_SUB,
                &sub_instruction, &sub_site)
            && failure_record_for_site(&p, records, count, sub_site, &sub_rank)
            && depth_rank != sub_rank && depth_rank != entry_rank && sub_rank != entry_rank);
        CHECK(records[depth_rank].start == 134 && records[depth_rank].end == 145
            && records[sub_rank].start == 139 && records[sub_rank].end == 144);
        printf("RD ranks depth=%zu subtraction=%zu entry=%zu\n", depth_rank + 1, sub_rank + 1, entry_rank + 1);
    }
    const SolMir *mir = NULL;
    SolIrCallableId root = p.c.materialization.images[p.c.linkage.callables[p.n.entries[0].callable].instance].source_callable;
    CHECK(helper_panic_provider(&p, root, &mir) == SOL_MIR_CALLEE_FOUND && mir);
    const int64_t inputs[] = {6, 7, INT64_MIN + 6};
    for (size_t i = 0; mir && i < 3; ++i) {
        SolInterpreterValue argument = {.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = inputs[i]};
        ScalarRecursionTrace trace = {0};
        SolMirEvaluateRequest mr = {.ir = p.c.program.ir, .entry = mir, .arguments = &argument,
            .argument_count = 1, .callee_provider = helper_panic_provider, .callee_context = &p,
            .limits = {.steps = 100000, .call_depth = 8, .value_nodes = 100000,
                .text_bytes = 100000, .host_calls = 1000}, .trace_events = 4096,
            .trace_observer = scalar_recursion_trace, .trace_context = &trace};
        SolMirEvaluateResult result; sol_mir_evaluate_result_init(&result);
        bool ok = sol_mir_evaluate(&mr, &result);
        printf("RD MIR input=%" PRId64 " ok=%d code=%d peak=%zu calls=%zu resumes=%zu returns=%zu span=%zu:%zu\n",
            inputs[i], ok, (int)result.diagnostic.code, result.used.call_depth, trace.calls,
            trace.resumes, trace.returns, result.diagnostic.span.start, result.diagnostic.span.end);
        CHECK(result.used.call_depth == 8 && trace.calls == 8 && !result.trace_truncated);
        if (i == 0) CHECK(ok && result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == 720 && trace.resumes == 0 && trace.returns == 8);
        else if (i == 1) CHECK(!ok && result.diagnostic.code == SOL_INTERPRETER_CALL_DEPTH_LIMIT
            && trace.resumes == 8 && trace.returns == 0
            && result.diagnostic.span.start == records[depth_rank].start
            && result.diagnostic.span.end == records[depth_rank].end);
        else CHECK(!ok && result.diagnostic.code == SOL_INTERPRETER_INTEGER_OVERFLOW
            && trace.resumes == 7 && trace.returns == 0
            && result.diagnostic.span.start == records[sub_rank].start
            && result.diagnostic.span.end == records[sub_rank].end);
        sol_mir_evaluate_result_free(&result);
    }
    SolWasmScalarUsage usage = first.usage;
#define RD_LIMIT(field, value) do { \
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits(); limits.field = (value); \
    request.limits = &limits; \
    CHECK((value) > 1 && sol_wasm_scalar_build_scalar(&request, &out, &f.d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&out.usage, &usage)); \
    sol_wasm_scalar_output_free(&out); --limits.field; \
    CHECK(sol_wasm_scalar_build_scalar(&request, &out, &f.d) == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED \
        && output_zero(&out)); sol_wasm_scalar_output_free(&out); \
    ++limits.field; CHECK(sol_wasm_scalar_build_scalar(&request, &out, &f.d) == SOL_WASM_SCALAR_OK \
        && usage_equal(&out.usage, &usage)); sol_wasm_scalar_output_free(&out); \
    printf("RD quota " #field " exact=%zu below=%zu recovered\n", (size_t)(value), (size_t)(value)-1); \
} while (0)
    RD_LIMIT(max_functions, usage.functions);
    RD_LIMIT(max_blocks, usage.blocks);
    RD_LIMIT(max_edges, usage.edges);
    RD_LIMIT(max_values, usage.values);
    RD_LIMIT(max_locals, usage.locals);
    RD_LIMIT(max_generated_nodes, usage.generated_nodes);
    RD_LIMIT(max_provenance_records, usage.provenance_records);
    RD_LIMIT(max_work_bytes, usage.work_bytes);
    RD_LIMIT(max_scratch_bytes, usage.scratch_bytes);
    RD_LIMIT(max_owned_bytes, usage.owned_bytes);
    RD_LIMIT(max_output_bytes, usage.output_bytes);
#undef RD_LIMIT
    request.limits = NULL;
    CHECK(sol_wasm_scalar_build_metered(&request, 60, &out, &f.d)
        == SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE && output_zero(&out));
    p.l.authentication ^= 1;
    CHECK(sol_wasm_scalar_build_scalar(&request, &out, &f.d)
        == SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE && output_zero(&out));
    p.l.authentication ^= 1;
    CHECK(sol_wasm_scalar_build_scalar(&request, &out, &f.d) == SOL_WASM_SCALAR_OK
        && usage_equal(&out.usage, &usage) && out.bytes.count == first.bytes.count
        && !memcmp(out.bytes.bytes, first.bytes.bytes, first.bytes.count));
    printf("RD rejected metered and unauthenticated owner; valid owner recovered\n");
done_recursion:
    sol_wasm_scalar_output_free(&first); sol_wasm_scalar_output_free(&out);
    pipeline_free(&p); fixture_free(&f);
    sol_validated_ir_free(validated); sol_compilation_free(session);
    sol_validated_ir_free(normal); sol_compilation_free(normal_session);
}

static void test_scalar_recursion_shifted_public(void) {
    static const char text[] = "module conformance.scalar_factorial\n\n"
        "public function fact(n: Int64) -> Int64 effects { pure } {\n"
        "    if n == 0 { return 1 } else { return n * fact(n - 1) }\n}\n\n"
        "@entry\npublic function launch(n: Int64) -> Int64 effects { pure } {\n"
        "    return fact(n)\n}\n";
    Pipeline p; SolDiagnostics d; SolWasmScalarOutput out;
    SolCompilationSession *session = NULL; SolValidatedIr *validated = NULL;
    char *directory = NULL, *source = NULL;
    pipeline_init(&p); sol_diagnostics_init(&d); sol_wasm_scalar_output_init(&out);
    CHECK(test_artifact_parent());
    directory = test_artifact_root("scalar-rd-public");
    CHECK(directory != NULL);
    if (!directory) goto done;
    source = joined_path(directory, "main.sol");
    CHECK(source != NULL);
    if (!source) goto done;
    FILE *file = fopen(source, "wb");
    CHECK(file != NULL);
    if (!file) goto done;
    bool written = fwrite(text, 1, sizeof text - 1, file) == sizeof text - 1;
    bool closed = fclose(file) == 0;
    CHECK(written && closed);
    if (!written || !closed) goto done;
    session = sol_compilation_create();
    CHECK(session != NULL);
    if (!session) goto done;
    bool ready = sol_compilation_compile_wasm_path(session, directory) == SOL_COMPILATION_SUCCEEDED
        && sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED
        && validated;
    CHECK(ready);
    if (!ready) goto done;
    sol_compilation_free(session); session = NULL;
    SolIr *ir = &validated->ir;
    size_t helper = named(ir, "fact");
    CHECK(helper < ir->callable_count);
    if (helper >= ir->callable_count) goto done;
    ready = pipeline_build_ir(ir, &d, &p, named(ir, "launch"), SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(ready);
    if (!ready) goto done;
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    SolWasmScalarTestCallCatalogEntry rows[2]; SolWasmScalarTestCallCatalog graph;
    CHECK(sol_mir_runtime_lowered_program_validate(&p.l, NULL));
    CHECK(sol_wasm_scalar_test_call_catalog(&request, rows, 2, &graph) == SOL_WASM_SCALAR_OK
        && graph.calls == 2 && graph.edges == 2 && graph.has_cycle);
    CHECK(sol_wasm_scalar_build_scalar(&request, &out, &d)
        == SOL_WASM_SCALAR_OK);
    printf("SR public helper owner=valid catalog=2 emitted=%d\n", out.bytes.count != 0);
done:
    sol_wasm_scalar_output_free(&out); pipeline_free(&p); sol_diagnostics_free(&d);
    sol_validated_ir_free(validated); sol_compilation_free(session);
    if (source) (void)unlink(source);
    if (directory) (void)rmdir(directory);
    free(source); free(directory);
}

typedef struct {
    int64_t input, value;
    int32_t code;
} ScalarCompoundCase;

static bool invoke_compound_matrix(const SolWasmBackendBytes *bytes, const char *entry,
    const ScalarCompoundCase *cases, size_t count, int32_t *sites) {
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine ? wasm_store_new(engine) : NULL;
    wasm_byte_vec_t input = {bytes->count, (wasm_byte_t *)bytes->bytes};
    wasm_module_t *module = store ? wasm_module_new(store, &input) : NULL;
    wasm_extern_vec_t exports = WASM_EMPTY_VEC, none = WASM_EMPTY_VEC;
    wasm_instance_t *instance = NULL;
    wasm_trap_t *trap = NULL;
    size_t fn = SIZE_MAX, code = SIZE_MAX, site = SIZE_MAX;
    bool ok = module != NULL;
    if (ok) {
        wasm_importtype_vec_t imports;
        wasm_exporttype_vec_t types;
        wasm_module_imports(module, &imports);
        ok = imports.size == 0;
        wasm_importtype_vec_delete(&imports);
        wasm_module_exports(module, &types);
        for (size_t i = 0; i < types.size; ++i) {
            const wasm_name_t *name = wasm_exporttype_name(types.data[i]);
            if (name_equal(name, entry)) fn = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_CODE_EXPORT)) code = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_SITE_EXPORT)) site = i;
        }
        ok = ok && types.size == 3 && fn != SIZE_MAX && code != SIZE_MAX && site != SIZE_MAX;
        wasm_exporttype_vec_delete(&types);
    }
    if (ok) instance = wasm_instance_new(store, module, &none, &trap);
    if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
    if (ok && instance) {
        wasm_instance_exports(instance, &exports);
        wasm_func_t *f = wasm_extern_as_func(exports.data[fn]);
        wasm_global_t *c = wasm_extern_as_global(exports.data[code]);
        wasm_global_t *s = wasm_extern_as_global(exports.data[site]);
        ok = f && c && s;
        for (size_t i = 0; ok && i < count; ++i) {
            wasm_val_t arg[] = {{.kind = WASM_I64, .of.i64 = cases[i].input}};
            wasm_val_t result_data[1], cv, sv;
            wasm_val_vec_t args = WASM_ARRAY_VEC(arg), result = WASM_ARRAY_VEC(result_data);
            trap = wasm_func_call(f, &args, &result);
            if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; break; }
            wasm_global_get(c, &cv);
            wasm_global_get(s, &sv);
            printf("SCA input=%" PRId64 " value=%" PRId64 " code=%d site=%d\n",
                cases[i].input, result_data[0].of.i64, cv.of.i32, sv.of.i32);
            ok = result_data[0].kind == WASM_I64 && result_data[0].of.i64 == cases[i].value
                && cv.kind == WASM_I32 && cv.of.i32 == cases[i].code && sv.kind == WASM_I32
                && (cases[i].code ? sv.of.i32 > 0 : sv.of.i32 == 0);
            sites[i] = sv.of.i32;
        }
    } else ok = false;
    wasm_extern_vec_delete(&exports);
    if (instance) wasm_instance_delete(instance);
    if (module) wasm_module_delete(module);
    if (store) wasm_store_delete(store);
    if (engine) wasm_engine_delete(engine);
    return ok;
}

static void test_checked_i64_order(void) {
    const char *directory = SOL_TEST_SOURCE_DIR "/tests/conformance/p4_wasm_checked_i64_order";
    Fixture f; Pipeline p; SolWasmScalarOutput output;
    fixture_init(&f); pipeline_init(&p); sol_wasm_scalar_output_init(&output);
    bool ok = fixture_load(&f, directory)
        && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(ok);
    if (!ok || p.n.entry_count != 1) goto done;
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    ok = sol_wasm_scalar_build_scalar(&request, &output, &f.d) == SOL_WASM_SCALAR_OK;
    CHECK(ok);
    if (!ok) goto done;
    SolMirLinkageDigest digest;
    CHECK(sol_mir_linkage_test_sha256(output.bytes.bytes, output.bytes.count, &digest));
    printf("WCI scalar Wasm sha256=");
    for (size_t i = 0; i < sizeof digest.bytes; ++i) printf("%02x", digest.bytes[i]);
    printf("\n");
    size_t add_instruction = 0, add_site = 0, div_instruction = 0, div_site = 0;
    Provenance records[64]; size_t count = 0, add_record = 0, div_record = 0;
    ok = failure_for(&p, SOL_MIR_OPERATION_I64_ADD, false, &add_instruction, &add_site)
        && failure_for(&p, SOL_MIR_OPERATION_I64_DIV, false, &div_instruction, &div_site)
        && provenance_decode(&output.bytes, records, 64, &count)
        && failure_record_for_site(&p, records, count, add_site, &add_record)
        && failure_record_for_site(&p, records, count, div_site, &div_record);
    const SolMirOperationArithmeticPlan *add_plan = ok ? plan_at(&p, add_instruction) : NULL;
    const SolMirOperationArithmeticPlan *div_plan = ok ? plan_at(&p, div_instruction) : NULL;
    ok = ok && add_plan && div_plan
        && add_plan->operand_recipe < p.c.representation.recipe_count
        && div_plan->operand_recipe < p.c.representation.recipe_count
        && p.c.representation.recipes[add_plan->operand_recipe].kind == SOL_MIR_RECIPE_INT64
        && p.c.representation.recipes[div_plan->operand_recipe].kind == SOL_MIR_RECIPE_INT64
        && add_plan->failures == SOL_MIR_OPERATION_FAILURE_OVERFLOW
        && div_plan->failures == (SOL_MIR_OPERATION_FAILURE_OVERFLOW
            | SOL_MIR_OPERATION_FAILURE_DIVISION_BY_ZERO);
    const char *add = strstr(f.ir.source_bytes, "a + 1");
    const char *div = strstr(f.ir.source_bytes, "(a + 1) / b");
    if (ok && add && div)
        printf("WCI scalar add span=%u:%u expected=%zu:%zu div span=%u:%u expected=%zu:%zu\n",
            records[add_record].start, records[add_record].end,
            (size_t)(add - f.ir.source_bytes), (size_t)(add - f.ir.source_bytes) + strlen("a + 1"),
            records[div_record].start, records[div_record].end,
            (size_t)(div - f.ir.source_bytes) + 1, (size_t)(div - f.ir.source_bytes) + strlen("(a + 1) / b"));
    ok = ok && add && div && records[add_record].start == (size_t)(add - f.ir.source_bytes)
        && records[add_record].end == (size_t)(add - f.ir.source_bytes) + strlen("a + 1")
        && records[div_record].start == (size_t)(div - f.ir.source_bytes) + 1
        && records[div_record].end == (size_t)(div - f.ir.source_bytes) + strlen("(a + 1) / b");
    CHECK(ok);
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine ? wasm_store_new(engine) : NULL;
    wasm_byte_vec_t input = {output.bytes.count, (wasm_byte_t *)output.bytes.bytes};
    wasm_module_t *module = store ? wasm_module_new(store, &input) : NULL;
    wasm_extern_vec_t exports = WASM_EMPTY_VEC, none = WASM_EMPTY_VEC;
    wasm_instance_t *instance = NULL; wasm_trap_t *trap = NULL;
    size_t fn = SIZE_MAX, code = SIZE_MAX, site = SIZE_MAX;
    if (ok && module) {
        wasm_exporttype_vec_t types;
        wasm_module_exports(module, &types);
        for (size_t i = 0; i < types.size; ++i) {
            const wasm_name_t *name = wasm_exporttype_name(types.data[i]);
            if (name_equal(name, p.n.entries[0].symbol.bytes)) fn = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_CODE_EXPORT)) code = i;
            if (name_equal(name, SOL_WASM_SCALAR_FAILURE_SITE_EXPORT)) site = i;
        }
        wasm_exporttype_vec_delete(&types);
        ok = fn != SIZE_MAX && code != SIZE_MAX && site != SIZE_MAX;
    } else ok = false;
    if (ok) instance = wasm_instance_new(store, module, &none, &trap);
    if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; }
    if (ok && instance) {
        wasm_instance_exports(instance, &exports);
        wasm_func_t *entry = wasm_extern_as_func(exports.data[fn]);
        wasm_global_t *cg = wasm_extern_as_global(exports.data[code]);
        wasm_global_t *sg = wasm_extern_as_global(exports.data[site]);
        const int64_t args[][2] = {{9,2},{INT64_MAX,0},{4,0},{9,2}};
        const int64_t values[] = {5,0,0,5};
        const int32_t codes[] = {0,2,3,0};
        const int32_t sites[] = {0,(int32_t)(add_record + 1),(int32_t)(div_record + 1),0};
        ok = entry && cg && sg;
        for (size_t i = 0; ok && i < 4; ++i) {
            wasm_val_t avs[] = {{.kind=WASM_I64,.of.i64=args[i][0]},
                {.kind=WASM_I64,.of.i64=args[i][1]}}, value[1], cv, sv;
            wasm_val_vec_t av = WASM_ARRAY_VEC(avs), rv = WASM_ARRAY_VEC(value);
            trap = wasm_func_call(entry, &av, &rv);
            if (trap) { wasm_trap_delete(trap); trap = NULL; ok = false; break; }
            wasm_global_get(cg, &cv); wasm_global_get(sg, &sv);
            printf("WCI scalar case=%zu value=%" PRId64 " code=%d site=%d\n",
                i, value[0].of.i64, cv.of.i32, sv.of.i32);
            ok = value[0].kind == WASM_I64 && value[0].of.i64 == values[i]
                && cv.kind == WASM_I32 && cv.of.i32 == codes[i]
                && sv.kind == WASM_I32 && sv.of.i32 == sites[i];
        }
    } else ok = false;
    CHECK(ok);
    wasm_extern_vec_delete(&exports);
    if (instance) wasm_instance_delete(instance);
    if (module) wasm_module_delete(module);
    if (store) wasm_store_delete(store);
    if (engine) wasm_engine_delete(engine);
done:
    sol_wasm_scalar_output_free(&output); pipeline_free(&p); fixture_free(&f);
}

static void test_compound_rhs(bool call) {
    char directory[512];
    snprintf(directory, sizeof directory, "%s/tests/conformance/p42_scalar_compound_rhs_%s",
        SOL_TEST_SOURCE_DIR, call ? "call" : "join");
    Fixture f; Pipeline p; SolWasmScalarOutput output;
    fixture_init(&f); pipeline_init(&p); sol_wasm_scalar_output_init(&output);
    bool ready = fixture_load(&f, directory) && pipeline_build(&f, &p, "launch", SOL_MIR_PROGRAM_ROOT_ENTRY);
    CHECK(ready);
    if (!ready || p.n.entry_count != 1) goto done;
    SolWasmScalarBuildRequest request = {&p.l, directory, NULL};
    size_t attempts = sol_wasm_scalar_test_allocation_attempts();
    SolWasmScalarResult result = sol_wasm_scalar_build_scalar(&request, &output, &f.d);
    size_t allocations = sol_wasm_scalar_test_allocation_attempts() - attempts;
    CHECK(result == SOL_WASM_SCALAR_OK);
    if (result != SOL_WASM_SCALAR_OK) goto done;
    SolMirLinkageDigest digest;
    CHECK(sol_mir_linkage_test_sha256(output.bytes.bytes, output.bytes.count, &digest));
    printf("SCA %s Wasm sha256=", call ? "call" : "join");
    for (size_t i = 0; i < sizeof digest.bytes; ++i) printf("%02x", digest.bytes[i]);
    printf("\n");
    static const ScalarCompoundCase calls[] = {
        {4, INT64_MAX, 0}, {0, 0, 3}, {2, 0, 2}, {4, INT64_MAX, 0}
    };
    static const ScalarCompoundCase joins[] = {
        {-1, 42, 0}, {2, 84, 0}, {0, 0, 3}, {4, 0, 3}, {2, 84, 0}
    };
    int32_t sites[5] = {0};
    CHECK(invoke_compound_matrix(&output.bytes, p.n.entries[0].symbol.bytes,
        call ? calls : joins, call ? 4 : 5, sites));
    size_t rhs_instruction = 0, rhs_site = 0, update_instruction = 0, update_site = 0;
    CHECK(failure_for(&p, SOL_MIR_OPERATION_I64_DIV, false, &rhs_instruction, &rhs_site));
    CHECK(failure_for(&p, call ? SOL_MIR_OPERATION_I64_ADD : SOL_MIR_OPERATION_I64_DIV,
        true, &update_instruction, &update_site));
    Provenance records[64]; size_t count = 0, rhs_record = 0, update_record = 0;
    CHECK(provenance_decode(&output.bytes, records, 64, &count));
    CHECK(failure_record_for_site(&p, records, count, rhs_site, &rhs_record));
    CHECK(failure_record_for_site(&p, records, count, update_site, &update_record));
    CHECK((size_t)sites[call ? 1 : 2] == rhs_record + 1
        && (size_t)sites[call ? 2 : 3] == update_record + 1 && rhs_record != update_record);
    const char *rhs_text = strstr(f.ir.source_bytes, "4 / n");
    const char *update_text = strstr(f.ir.source_bytes, call ? "total += quotient(n)" : "total /= if");
    CHECK(rhs_text && records[rhs_record].start == (size_t)(rhs_text - f.ir.source_bytes)
        && records[rhs_record].end == (size_t)(rhs_text - f.ir.source_bytes) + strlen("4 / n"));
    CHECK(update_text && records[update_record].start == (size_t)(update_text - f.ir.source_bytes)
        && records[update_record].end > records[update_record].start);
    CHECK(compound_cleanup_order(&p));
    const SolMirOperationArithmeticPlan *update_plan = plan_at(&p, update_instruction);
    CHECK(update_plan != NULL);
    if (update_plan) {
        const SolMirMaterialization *m = &p.c.materialization;
        printf("SCA owner %s image=%zu update=%zu block=%zu place=%zu stage=%zu right=%zu result=%zu\n",
            call ? "call" : "join", update_plan->image, update_instruction,
            m->instructions[update_instruction].block, m->instructions[update_instruction].place,
            update_plan->previous, update_plan->right, update_plan->result);
        for (size_t i = 0; i < m->instruction_count; ++i) {
            const SolMirMaterializedInstruction *item = &m->instructions[i];
            if ((item->kind == SOL_MIR_INST_TEMPORARY_INIT || item->kind == SOL_MIR_INST_TEMPORARY_DROP)
                && item->temporary == update_plan->previous)
                printf("SCA stage instruction=%zu block=%zu kind=%d left=%zu event=%zu\n",
                    i, item->block, (int)item->kind, item->left, p.l.image_instructions[i].cleanup_event);
        }
        for (size_t e = 0; e < p.q.event_count; ++e) {
            const SolMirRuntimeCleanupEvent *event = &p.q.events[e];
            if (event->owner != update_plan->image) continue;
            for (size_t j = 0; j < event->transitions.count; ++j) {
                const SolMirRuntimeCleanupTransition *t = &p.q.transitions[event->transitions.offset + j];
                printf("SCA transition event=%zu block=%zu operation=%zu phase=%d role=%d outcome=%d edge=%zu actions=%zu+%zu\n",
                    e, event->block, event->operation, (int)event->phase, (int)t->edge_role,
                    (int)t->outcome, t->source_edge, t->actions.offset, t->actions.count);
                for (size_t k = 0; k < t->actions.count; ++k) {
                    const SolMirRuntimeCleanupAction *a = &p.q.actions[t->actions.offset + k];
                    printf("SCA action=%zu kind=%d target=%zu recipe=%zu flags=%u\n",
                        t->actions.offset + k, (int)a->kind, a->target, a->recipe, a->flags);
                }
            }
        }
    }
    printf("SCA provenance %s rhs=%zu symbol=%.*s path=%.*s span=%u:%u update=%zu symbol=%.*s path=%.*s span=%u:%u\n",
        call ? "call" : "join", rhs_record + 1,
        (int)records[rhs_record].symbol_length, records[rhs_record].symbol,
        (int)records[rhs_record].path_length, records[rhs_record].path,
        records[rhs_record].start, records[rhs_record].end, update_record + 1,
        (int)records[update_record].symbol_length, records[update_record].symbol,
        (int)records[update_record].path_length, records[update_record].path,
        records[update_record].start, records[update_record].end);
    const SolMir *mir = NULL;
    CHECK(helper_panic_provider(&p, named(&f.ir, "launch"), &mir) == SOL_MIR_CALLEE_FOUND && mir);
    const ScalarCompoundCase *matrix = call ? calls : joins;
    size_t matrix_count = call ? 4 : 5;
    for (size_t i = 0; mir && i < matrix_count; ++i) {
        SolInterpreterValue arg = {.kind = SOL_INTERPRETER_VALUE_INT64, .as.integer = matrix[i].input};
        ScalarRecursionTrace trace = {0};
        SolMirEvaluateRequest mr = {.ir = &f.ir, .entry = mir, .arguments = &arg,
            .argument_count = 1, .callee_provider = helper_panic_provider, .callee_context = &p,
            .limits = {.steps = 100000, .call_depth = 8, .value_nodes = 100000,
                .text_bytes = 100000, .host_calls = 1000}, .trace_events = 100000,
            .trace_observer = scalar_recursion_trace, .trace_context = &trace};
        SolMirEvaluateResult observed; sol_mir_evaluate_result_init(&observed);
        bool ok = sol_mir_evaluate(&mr, &observed);
        printf("SCA MIR %s input=%" PRId64 " ok=%d value=%" PRId64
            " code=%d span=%zu:%zu calls=%zu resumes=%zu\n", call ? "call" : "join",
            matrix[i].input, ok, ok ? observed.value.as.integer : 0,
            (int)observed.diagnostic.code, observed.diagnostic.span.start,
            observed.diagnostic.span.end, trace.calls, trace.resumes);
        CHECK(!observed.trace_truncated);
        if (!matrix[i].code) {
            CHECK(ok && observed.value.kind == SOL_INTERPRETER_VALUE_INT64
                && observed.value.as.integer == matrix[i].value);
        } else {
            size_t id = i == (call ? 1u : 2u) ? rhs_site : update_site;
            CHECK(!ok && observed.diagnostic.code == (matrix[i].code == 2
                ? SOL_INTERPRETER_INTEGER_OVERFLOW : SOL_INTERPRETER_DIVISION_BY_ZERO)
                && observed.diagnostic.span.start == p.n.failure_sites[id].source.start
                && observed.diagnostic.span.end == p.n.failure_sites[id].source.end);
        }
        sol_mir_evaluate_result_free(&observed);
    }
    size_t work = output.usage.work_bytes, scratch = output.usage.scratch_bytes;
    size_t owned = output.usage.owned_bytes;
    printf("SCA %s work=%zu scratch=%zu owned=%zu allocation-attempts=%zu\n",
        call ? "call" : "join", work, scratch, owned, allocations);
    sol_wasm_scalar_output_free(&output);
    SolWasmScalarLimits limits = sol_wasm_scalar_default_limits();
    request.limits = &limits;
    limits.max_work_bytes = work;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &f.d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    if (work) {
        limits.max_work_bytes = work - 1;
        CHECK(sol_wasm_scalar_build_scalar(&request, &output, &f.d)
            == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
        sol_wasm_scalar_output_free(&output);
    }
    limits = sol_wasm_scalar_default_limits();
    limits.max_scratch_bytes = scratch;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &f.d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    if (scratch) {
        limits.max_scratch_bytes = scratch - 1;
        CHECK(sol_wasm_scalar_build_scalar(&request, &output, &f.d)
            == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
        sol_wasm_scalar_output_free(&output);
    }
    limits = sol_wasm_scalar_default_limits();
    limits.max_owned_bytes = owned;
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &f.d) == SOL_WASM_SCALAR_OK);
    sol_wasm_scalar_output_free(&output);
    if (owned) {
        limits.max_owned_bytes = owned - 1;
        CHECK(sol_wasm_scalar_build_scalar(&request, &output, &f.d)
            == SOL_WASM_SCALAR_RESOURCE_EXHAUSTED && output_zero(&output));
        sol_wasm_scalar_output_free(&output);
    }
    request.limits = NULL;
    for (size_t i = 1; i <= allocations; ++i) {
        sol_wasm_scalar_test_fail_allocation_after(sol_wasm_scalar_test_allocation_attempts() + i);
        CHECK(sol_wasm_scalar_build_scalar(&request, &output, &f.d)
            == SOL_WASM_SCALAR_ALLOCATION_FAILED && output_zero(&output));
        sol_wasm_scalar_test_fail_allocation_after(0);
        sol_wasm_scalar_output_free(&output);
    }
    CHECK(sol_wasm_scalar_build_scalar(&request, &output, &f.d) == SOL_WASM_SCALAR_OK);
done:
    sol_wasm_scalar_output_free(&output); pipeline_free(&p); fixture_free(&f);
}

#define test_limits_and_usage(...) SOL_TEST_RUN(test_limits_and_usage(__VA_ARGS__))
#define test_call_scratch_limit(...) SOL_TEST_RUN(test_call_scratch_limit(__VA_ARGS__))
#define test_final_acceptance(...) do { SOL_TEST_RUN(test_checked_i64_order()); SOL_TEST_RUN(test_compound_rhs(true)); \
    SOL_TEST_RUN(test_compound_rhs(false)); SOL_TEST_RUN(test_final_acceptance(__VA_ARGS__)); \
    SOL_TEST_RUN(test_direct_recursion_mir("entry", false)); \
    SOL_TEST_RUN(test_direct_recursion_mir("mutual", true)); \
    SOL_TEST_RUN(test_scalar_recursion()); \
    SOL_TEST_RUN(test_scalar_recursion_shifted_public()); \
    SOL_TEST_RUN(test_scalar_metered_loop()); \
    SOL_TEST_RUN(test_scalar_helper_panic()); \
    SOL_TEST_RUN(test_scalar_panic_literals()); \
    SOL_TEST_RUN(test_scalar_panic_witness(false)); \
    SOL_TEST_RUN(test_scalar_panic_witness(true)); \
    SOL_TEST_RUN(test_scalar_nullary_panic()); \
    SOL_TEST_RUN(test_scalar_inout_producer()); \
    SOL_TEST_RUN(test_scalar_entry_input(1)); SOL_TEST_RUN(test_scalar_entry_input(2)); \
    SOL_TEST_RUN(test_scalar_requires(false)); SOL_TEST_RUN(test_scalar_requires(true)); \
    SOL_TEST_RUN(test_scalar_ensures()); SOL_TEST_RUN(test_scalar_old(false)); SOL_TEST_RUN(test_scalar_old(true)); \
    SOL_TEST_RUN(test_scalar_contract_cfg(false)); SOL_TEST_RUN(test_scalar_contract_cfg(true)); \
    SOL_TEST_RUN(test_scalar_guard(false)); SOL_TEST_RUN(test_scalar_guard(true)); SOL_TEST_RUN(test_scalar_composed(false)); \
    SOL_TEST_RUN(test_scalar_composed(true)); } while (0)
#define test_allocation_sweep(...) SOL_TEST_RUN(test_allocation_sweep(__VA_ARGS__))
#define test_fixture(...) SOL_TEST_RUN(test_fixture(__VA_ARGS__))
#define test_rejections(...) SOL_TEST_RUN(test_rejections(__VA_ARGS__))
#define test_compound_rejection(...) SOL_TEST_RUN(test_compound_rejection(__VA_ARGS__))
#define test_compound_overflow(...) SOL_TEST_RUN(test_compound_overflow(__VA_ARGS__))
#define test_arithmetic_failure(...) SOL_TEST_RUN(test_arithmetic_failure(__VA_ARGS__))
#define test_call_catalog(...) SOL_TEST_RUN(test_call_catalog(__VA_ARGS__))
#define test_provenance_limit(...) SOL_TEST_RUN(test_provenance_limit(__VA_ARGS__))
#define test_relocated_canonicality(...) SOL_TEST_RUN(test_relocated_canonicality(__VA_ARGS__))
#define test_internal_root_order(...) SOL_TEST_RUN(test_internal_root_order(__VA_ARGS__))
#define test_call_failure_fixture(...) SOL_TEST_RUN(test_call_failure_fixture(__VA_ARGS__))
#define test_call_failure_reset(...) SOL_TEST_RUN(test_call_failure_reset(__VA_ARGS__))
#define test_call_depth_boundary(...) SOL_TEST_RUN(test_call_depth_boundary(__VA_ARGS__))
#define test_call_root_order(...) SOL_TEST_RUN(test_call_root_order(__VA_ARGS__))

int main(void) { SolWasmScalarOutput output;sol_wasm_scalar_output_init(&output);CHECK(sol_wasm_scalar_build_scalar(NULL,&output,NULL)==SOL_WASM_SCALAR_INVALID_ARGUMENT);CHECK(sol_wasm_scalar_validate_scalar(NULL)==SOL_WASM_SCALAR_INVALID_ARGUMENT);SolWasmBackendBytes malformed={(uint8_t*)"x",1};CHECK(sol_wasm_scalar_validate_scalar(&malformed)==SOL_WASM_SCALAR_WASMTIME_VALIDATION_FAILED);CHECK(sol_wasm_scalar_test_parallel_moves());CHECK(sol_wasm_scalar_test_rejects_capture_snapshot());CHECK(sol_wasm_scalar_test_rejects_resume_failure());CHECK(sol_wasm_scalar_test_size_add_overflow());sol_wasm_scalar_output_free(&output);test_limits_and_usage();test_call_scratch_limit();test_final_acceptance();test_allocation_sweep();test_fixture("p42_scalar","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,29);test_fixture("p42_scalar_zero_loop","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,31);test_fixture("p42_scalar_checked","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,42);test_fixture("p42_scalar_compound","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,42);test_fixture("p42_scalar_sub_success","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,-5);test_fixture("p42_scalar_div_success","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,-4);test_fixture("p42_scalar_rem_success","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,-1);test_fixture("p42_scalar_mul_success","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,0);test_fixture("p42_scalar_mul_signed","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,-12);test_fixture("p42_scalar_neg_success","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,-7);test_fixture("p42_scalar_compound_div","launch",SOL_MIR_PROGRAM_ROOT_ENTRY,4);test_fixture("p42_scalar_internal","scalar",SOL_MIR_PROGRAM_ROOT_INTERNAL_FIXTURE,0);test_rejections();test_compound_rejection();test_compound_overflow();test_arithmetic_failure("p42_scalar_add_overflow",SOL_MIR_OPERATION_I64_ADD,false,2);test_arithmetic_failure("p42_scalar_sub_overflow",SOL_MIR_OPERATION_I64_SUB,false,2);test_arithmetic_failure("p42_scalar_mul_overflow",SOL_MIR_OPERATION_I64_MUL,false,2);test_arithmetic_failure("p42_scalar_neg_overflow",SOL_MIR_OPERATION_I64_NEG,false,2);test_arithmetic_failure("p42_scalar_divzero",SOL_MIR_OPERATION_I64_DIV,false,3);test_arithmetic_failure("p42_scalar_remzero",SOL_MIR_OPERATION_I64_REM,false,3);test_arithmetic_failure("p42_scalar_div_overflow",SOL_MIR_OPERATION_I64_DIV,false,2);test_arithmetic_failure("p42_scalar_rem_overflow",SOL_MIR_OPERATION_I64_REM,false,2);test_arithmetic_failure("p42_scalar_compound_divzero",SOL_MIR_OPERATION_I64_DIV,true,3);test_call_catalog("p42_scalar_call",false,1,7);test_call_catalog("p42_scalar_call_args",false,1,5);test_call_catalog("p42_scalar_call_nested",false,2,19);test_call_catalog("p42_scalar_call_unit",false,1,0);test_call_catalog("p42_scalar_call_repeated",false,1,23);test_call_catalog("p42_scalar_call_cycle",true,0,0);test_provenance_limit();test_relocated_canonicality();test_internal_root_order();test_call_failure_fixture();test_call_failure_reset();test_call_depth_boundary(64,SOL_WASM_SCALAR_OK);test_call_depth_boundary(65,SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE);test_call_root_order();return failures==0?0:1;}
#undef main
static int sol_test_body(int argc, char **argv) {
    if (argc == 1) return sol_scalar_suite();
    if (argc != 3 || strcmp(argv[1], "--run-package") || argv[2][0] != '/') {
        fprintf(stderr, "usage: %s [--run-package <absolute-package-dir>]\n", argv[0]);
        return 1;
    }

    Fixture f;
    Pipeline p;
    SolWasmScalarOutput output;
    int64_t observed = 0;
    fixture_init(&f);
    pipeline_init(&p);
    sol_wasm_scalar_output_init(&output);
    bool ok = build_entry_bytes(argv[2], &output, &f, &p);
    if (!ok) {
        fprintf(stderr, "package loading, lowering, or scalar Wasm build failed\n");
    } else if (!invoke_named_observed(&output.bytes, p.n.entries[0].symbol.bytes, 0, 0,
        &observed)) {
        fprintf(stderr, "scalar Wasm invocation failed\n");
        ok = false;
    }
    sol_wasm_scalar_output_free(&output);
    pipeline_free(&p);
    fixture_free(&f);
    if (!ok) return 1;
    return printf("%" PRId64 "\n", observed) < 0 ? 1 : 0;
}
SOL_TEST_ARGV_ENTRY("wasm_scalar")
