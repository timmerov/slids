#include "parse.h"

#include <set>
#include <cassert>
#include <utility>

namespace parse {

int pushFrame(Tree& t) {
    int id = t.next_frame_id++;
    t.frame_id_stack.push_back(id);
    t.frame_entries_start_stack.push_back(t.live_entry_ids.size());
    return id;
}

void popFrame(Tree& t) {
    assert(!t.frame_id_stack.empty() && "popFrame: stack empty");
    std::size_t start = t.frame_entries_start_stack.back();
    t.live_entry_ids.resize(start);
    t.frame_entries_start_stack.pop_back();
    t.frame_id_stack.pop_back();
}

int allocFrameId(Tree& t) {
    return t.next_frame_id++;
}

int currentFrameId(Tree const& t) {
    assert(!t.frame_id_stack.empty() && "currentFrameId: no frame");
    return t.frame_id_stack.back();
}

int addEntry(Tree& t, Entry e) {
    e.parent_frame_id = currentFrameId(t);
    int id = static_cast<int>(t.entries.size());
    t.entries.push_back(std::move(e));
    t.live_entry_ids.push_back(id);
    return id;
}

bool declVisibleAt(Tree const& t, int decl_file, int access_file) {
    int n = (int)t.file_private_owner.size();
    // A compiler-synthesized declaration carries no file (-1); never gated.
    if (decl_file < 0 || decl_file >= n) return true;
    int owner = t.file_private_owner[decl_file];
    if (owner < 0) return true;              // reached on a public chain
    if (owner == access_file) return true;   // the owning template source itself
    // Everything in one zone sees everything else in it — which also covers
    // `decl_file == access_file`, and lets a privately imported module's own
    // `.sl` see its own `.slh` (both carry the outer source's owner).
    if (access_file >= 0 && access_file < n
        && t.file_private_owner[access_file] == owner) return true;
    return false;
}

bool entryVisibleAt(Tree const& t, Entry const& e, int access_file) {
    if (declVisibleAt(t, e.file_id, access_file)) return true;
    // A namespace is visible when ANY of its openings is (Entry::opening_files).
    for (int f : e.opening_files)
        if (declVisibleAt(t, f, access_file)) return true;
    return false;
}

int findInFrame(Tree const& t, int frame_id, std::string const& name) {
    for (int idx : t.live_entry_ids) {
        Entry const& e = t.entries[idx];
        // Namespace members share their enclosing frame's lifetime but are not
        // lexical occupants of it (they're reached by qualifier / open-ns chain);
        // a lexical dup check must skip them.
        if (e.owner_ns_frame >= 0) continue;
        if (e.parent_frame_id == frame_id && e.name == name) return idx;
    }
    return -1;
}

int findMemberDeclared(Tree const& t, int ns_frame, std::string const& name) {
    for (std::size_t id = 0; id < t.entries.size(); ++id) {
        Entry const& e = t.entries[id];
        if (e.name != name) continue;
        if (ns_frame == kGlobalFrame) {
            if (e.parent_frame_id == kGlobalFrame && e.owner_ns_frame < 0)
                return static_cast<int>(id);
        } else if (e.owner_ns_frame == ns_frame) {
            return static_cast<int>(id);
        }
    }
    return -1;
}

bool classHasField(ClassInfo const& info, std::string const& name) {
    for (std::string const& f : info.field_names)
        if (f == name) return true;
    return false;
}

bool userParamsEqual(std::vector<widen::TypeRef> const& a,
                     std::vector<widen::TypeRef> const& b) {
    if (a.size() != b.size()) return false;
    // Skip param 0 (`_$recv`): it differs by class between a base method and its
    // override, so it is never part of a method's user-visible signature.
    for (std::size_t i = 1; i < a.size(); ++i)
        if (widen::deepStrip(a[i]) != widen::deepStrip(b[i])) return false;
    return true;
}

int findMethodInFrame(Tree const& t, int ns_frame, std::string const& name,
                      std::vector<widen::TypeRef> const& params, int exclude) {
    if (ns_frame < 0) return -1;
    for (std::size_t id = 0; id < t.entries.size(); ++id) {
        if (static_cast<int>(id) == exclude) continue;
        Entry const& e = t.entries[id];
        if (e.kind == EntryKind::kFunction && e.owner_ns_frame == ns_frame
            && e.name == name && userParamsEqual(e.param_types, params))
            return static_cast<int>(id);
    }
    return -1;
}

widen::TypeRef baseTypeOf(ClassInfo const& info) {
    if (!info.field_names.empty() && info.field_names[0] == "_$base")
        return widen::strip(info.field_types[0]);
    return widen::kNoType;
}

std::string bareClassName(std::string const& name) {
    std::size_t lt = name.find('<');
    std::string s = lt == std::string::npos ? name : name.substr(0, lt);
    std::size_t colon = s.rfind(':');
    return colon == std::string::npos ? s : s.substr(colon + 1);
}

// True for a ROOT virtual class — one carrying its own hidden `_$vptr` (the vtable
// pointer) as the unnamed first field. A derived virtual class inherits the vptr through
// `_$base` and has NO `_$vptr` of its own, so the two are mutually exclusive at slot 0.
bool hasVptr(ClassInfo const& info) {
    return !info.field_names.empty() && info.field_names[0] == "_$vptr";
}

bool classIsVirtual(Tree const& t, widen::TypeRef cls) {
    int guard = static_cast<int>(t.classes.size()) + 2;
    for (widen::TypeRef c = widen::strip(cls); guard-- > 0; ) {
        auto it = t.classes.find(c);
        if (it == t.classes.end()) return false;
        if (hasVptr(it->second)) return true;
        c = baseTypeOf(it->second);
        if (c == widen::kNoType) return false;
    }
    return false;
}

widen::TypeRef classBaseType(Tree const& t, widen::TypeRef cls) {
    auto it = t.classes.find(widen::strip(cls));
    if (it == t.classes.end()) return widen::kNoType;
    return baseTypeOf(it->second);
}

std::vector<int> classAndBaseFrames(Tree const& t, widen::TypeRef cls) {
    std::vector<int> frames;
    // Backstop only: a cyclic base chain is the error reported by
    // resolve::checkClassByValueAcyclic (a base is a by-value `_$base` field); this
    // guard just bounds the walk so it can't hang before that diagnostic fires.
    int guard = static_cast<int>(t.classes.size()) + 2;
    for (widen::TypeRef c = widen::strip(cls); c != widen::kNoType && guard-- > 0; ) {
        int cid = classEntryForType(t, c);
        if (cid < 0) break;
        frames.push_back(t.entries[cid].ns_frame_id);
        c = classBaseType(t, c);
    }
    return frames;
}

int classEntryForType(Tree const& t, widen::TypeRef classType) {
    for (std::size_t id = 0; id < t.entries.size(); ++id) {
        Entry const& e = t.entries[id];
        if (e.kind == EntryKind::kClass && e.slids_type == classType)
            return static_cast<int>(id);
    }
    return -1;
}

int classEntryForFrame(Tree const& t, int ns_frame) {
    if (ns_frame < 0) return -1;   // -1 = no frame; a frameless class carries it too
    for (std::size_t id = 0; id < t.entries.size(); ++id) {
        Entry const& e = t.entries[id];
        if (e.kind == EntryKind::kClass && e.ns_frame_id == ns_frame)
            return static_cast<int>(id);
    }
    return -1;
}

std::string templateName(Tree const& t, int tmpl_entry) {
    auto it = t.templates.find(tmpl_entry);
    if (it != t.templates.end() && it->second.def) return it->second.def->name;
    return (tmpl_entry >= 0 && tmpl_entry < (int)t.entries.size())
        ? t.entries[tmpl_entry].name : std::string("?");
}

std::string instanceSpelling(Tree const& t, int tmpl_entry,
                             std::vector<widen::TypeRef> const& args) {
    std::string s = templateName(t, tmpl_entry);
    s += "<";
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i) s += ", ";
        s += widen::spellOrEmpty(args[i]);
    }
    return s + ">";
}

int classNsFrame(Tree const& t, widen::TypeRef cls) {
    int cid = classEntryForType(t, widen::strip(cls));
    return cid < 0 ? -1 : t.entries[cid].ns_frame_id;
}

widen::TypeRef entryType(Tree const& t, int entry_id) {
    assert(entry_id >= 0 && entry_id < static_cast<int>(t.entries.size())
        && "entryType: out of range");
    return t.entries[entry_id].slids_type;
}

char const* implicitMemberNoun(std::string const& name) {
    if (name == "_$ctor")  return "a constructor";
    if (name == "_$dtor")  return "a destructor";
    if (name == "op=")     return "a copy operator";
    if (name == "op<--")   return "a move operator";
    if (name == "op<-->")  return "a swap operator";
    return "";
}

bool isImplicitMember(std::string const& name) {
    return implicitMemberNoun(name)[0] != '\0';
}

bool isSelfTransferOp(Entry const& e, widen::TypeRef cls) {
    if (e.kind != EntryKind::kFunction || e.param_types.size() != 2
        || (e.name != "op=" && e.name != "op<--" && e.name != "op<-->")) return false;
    widen::TypeRef p = widen::strip(e.param_types[1]);
    return widen::form(p) == widen::Type::Form::kPointer
        && widen::deepStrip(widen::get(p).pointee) == widen::deepStrip(cls);
}

namespace {
// The author's deletion that denies `type` the transfer `opname`, or -1; `trail` collects
// the hops down to it and `*held` the first class met. A class enters `seen` once: one
// already there is known clean, or (a by-value cycle, an error reported elsewhere) is
// being searched, so the walk always terminates.
int findDeletedTransfer(Tree const& t, widen::TypeRef type, std::string const& opname,
                        std::vector<DeletedHop>& trail, std::set<widen::TypeRef>& seen,
                        widen::TypeRef& held) {
    using F = widen::Type::Form;
    if (type == widen::kNoType) return -1;
    widen::TypeRef s = widen::strip(type);
    F f = widen::form(s);
    if (f == F::kArray)
        return findDeletedTransfer(t, widen::get(s).elem, opname, trail, seen, held);
    if (f == F::kTuple) {
        for (widen::TypeRef slot : widen::get(s).slots) {
            int id = findDeletedTransfer(t, slot, opname, trail, seen, held);
            if (id >= 0) return id;
        }
        return -1;
    }
    auto it = t.classes.find(s);
    if (f != F::kSlid || it == t.classes.end() || !seen.insert(s).second) return -1;
    held = s;
    int frame = classNsFrame(t, s);
    if (frame >= 0)
        for (std::size_t id = 0; id < t.entries.size(); ++id) {
            Entry const& e = t.entries[id];
            if (e.owner_ns_frame == frame && e.name == opname && !e.synthesized
                && isSelfTransferOp(e, s))
                return e.is_deleted ? static_cast<int>(id) : -1;
        }
    ClassInfo const& info = it->second;
    for (std::size_t i = 0; i < info.field_types.size(); ++i) {
        trail.push_back({s, static_cast<int>(i), widen::kNoType});
        std::size_t hop = trail.size() - 1;
        widen::TypeRef inner = widen::kNoType;
        int id = findDeletedTransfer(t, info.field_types[i], opname, trail, seen, inner);
        if (id >= 0) { trail[hop].held = inner; return id; }
        trail.resize(hop);
    }
    return -1;
}
}  // namespace

int deletedTransfer(Tree const& t, widen::TypeRef cls, std::string const& opname,
                    std::vector<DeletedHop>* trail) {
    if (!t.any_deleted_transfer) return -1;
    std::vector<DeletedHop> hops;
    std::set<widen::TypeRef> seen;
    widen::TypeRef held = widen::kNoType;
    int id = findDeletedTransfer(t, cls, opname, hops, seen, held);
    if (trail) *trail = std::move(hops);
    return id;
}

namespace {
// A class's name as diagnostics spell it (a refinement's `$C` reads as `C`).
std::string quotedClass(Tree const& t, widen::TypeRef cls) {
    auto it = t.classes.find(widen::strip(cls));
    std::string n = it != t.classes.end() ? it->second.name : widen::spellOrEmpty(cls);
    if (!n.empty() && n[0] == '$') n.erase(0, 1);
    return "'" + n + "'";
}
}  // namespace

diagnostic::Record deletedTransferRecord(Tree const& t, widen::TypeRef cls,
                                         std::string const& opname, int file_id, int tok) {
    std::string adj = opname == "op=" ? "copyable"
                    : opname == "op<--" ? "movable" : "swappable";
    diagnostic::Record r{file_id, tok,
        "Variables of type " + quotedClass(t, cls) + " are not " + adj + ".", {}};
    std::vector<DeletedHop> trail;
    int id = deletedTransfer(t, cls, opname, &trail);
    for (std::size_t i = 0; i < trail.size(); ++i) {
        ClassInfo const& info = t.classes.at(trail[i].cls);
        widen::TypeRef held = trail[i].held;
        if (info.field_names[trail[i].field] == "_$base") {
            // A run of bases names only the ancestor the run ends at.
            if (i + 1 < trail.size()
                && t.classes.at(trail[i + 1].cls).field_names[trail[i + 1].field]
                       == "_$base") continue;
            ClassInfo const& h = t.classes.at(held);
            r.notes.push_back({h.def_file_id, h.def_tok,
                "because ancestor class " + quotedClass(t, held) + " is not " + adj});
            continue;
        }
        Node const* p = info.field_params[trail[i].field];
        r.notes.push_back({p ? p->file_id : info.def_file_id,
                           p ? p->name_tok : info.def_tok,
            "because field '" + info.field_names[trail[i].field] + "' of type "
            + quotedClass(t, held) + " is not " + adj});
    }
    if (id >= 0) r.notes.push_back({t.entries[id].file_id, t.entries[id].tok,
                                    "deleted here"});
    return r;
}

void reportDeletedUse(Tree const& t, int id, widen::TypeRef recv_cls,
                      std::string const& recv, int file_id, int tok,
                      diagnostic::Sink& diag) {
    Entry const& e = t.entries[id];
    int cid = classEntryForFrame(t, e.owner_ns_frame);
    widen::TypeRef owner = cid >= 0 ? widen::strip(t.entries[cid].slids_type)
                                    : widen::strip(recv_cls);
    if (isSelfTransferOp(e, owner)) {
        diagnostic::report(diag, deletedTransferRecord(t, owner, e.name, file_id, tok));
        return;
    }
    diagnostic::Record r{file_id, tok,
        (recv.empty() ? "Cannot call '" : "'" + recv + "' cannot call '") + e.name
        + "' because " + (owner == widen::strip(recv_cls) ? "" : "ancestor ")
        + "class " + quotedClass(t, owner) + " deleted the method.",
        {{e.file_id, e.tok, "deleted here"}}};
    // The method it deleted: the nearest ancestor's that is not itself a deletion.
    std::vector<int> frames = classAndBaseFrames(t, owner);
    for (std::size_t f = 1; f < frames.size(); ++f) {
        int found = -1;
        for (std::size_t j = 0; j < t.entries.size() && found < 0; ++j) {
            Entry const& b = t.entries[j];
            if (b.kind == EntryKind::kFunction && b.owner_ns_frame == frames[f]
                && b.name == e.name && !b.is_deleted
                && userParamsEqual(b.param_types, e.param_types))
                found = static_cast<int>(j);
        }
        if (found < 0) continue;
        int bc = classEntryForFrame(t, frames[f]);
        r.notes.push_back({t.entries[found].file_id, t.entries[found].tok,
            "defined in " + quotedClass(t, t.entries[bc].slids_type) + " here"});
        break;
    }
    diagnostic::report(diag, r);
}

std::unique_ptr<Node> makeReceiverParam(widen::TypeRef type, int file_id, int tok) {
    auto n = std::make_unique<Node>();
    n->kind = Kind::kParam;
    n->name = "_$recv";
    n->file_id = file_id;
    n->tok = tok;
    n->name_tok = tok;
    n->return_type = type;
    return n;
}

// Deep copy of a subtree — every field a parse node carries, the unique_ptr
// vectors recursing with null slots preserved (a switch default's absent
// label, an empty construction slot). Serves template instantiation (resolve)
// and the param-default fill (classify clones the validated default node at
// each call site). MUST enumerate every Node field — keep in sync with Node.
// A template-list constraint, deep (its inline set's terms included).
static std::unique_ptr<SpecConstraint> cloneSpec(SpecConstraint const* s) {
    if (!s) return nullptr;
    auto c = std::make_unique<SpecConstraint>();
    c->kind = s->kind;
    c->set_name = s->set_name;
    c->type_spelling = s->type_spelling;
    c->name_tok = s->name_tok;
    c->elem_binder = s->elem_binder;
    c->elem_binder_tok = s->elem_binder_tok;
    c->dim_binders = s->dim_binders;
    c->arity_binder = s->arity_binder;
    if (s->inline_set) c->inline_set = std::make_unique<TypeSetDecl>(*s->inline_set);
    return c;
}

std::unique_ptr<Node> cloneNode(Node const& n) {
    auto c = std::make_unique<Node>();
    c->kind = n.kind;
    c->name = n.name;
    c->text = n.text;
    c->return_type = n.return_type;
    c->return_type_seg_toks = n.return_type_seg_toks;
    c->nominal_type = n.nominal_type;
    c->inferred_type = n.inferred_type;
    c->op_type = n.op_type;
    c->alias_label = n.alias_label;
    c->strong_type = n.strong_type;
    c->file_id = n.file_id;
    c->tok = n.tok;
    c->name_tok = n.name_tok;
    c->resolved_entry_id = n.resolved_entry_id;
    c->range_dotdot_tok = n.range_dotdot_tok;
    c->for_reuse_id = n.for_reuse_id;
    c->label = n.label;
    c->loop_levels = n.loop_levels;
    c->is_const = n.is_const;
    c->const_method = n.const_method;
    c->is_global = n.is_global;
    c->global_group_id = n.global_group_id;
    c->is_reopen = n.is_reopen;
    c->is_incomplete = n.is_incomplete;
    c->is_construction = n.is_construction;
    c->fill_from_slot = n.fill_from_slot;
    c->is_temp_init = n.is_temp_init;
    c->ctor_no_args = n.ctor_no_args;
    c->ctor_lowered = n.ctor_lowered;
    c->class_op_chain = n.class_op_chain;
    c->op_collapse_head = n.op_collapse_head;
    c->op_bin_eid = n.op_bin_eid;
    c->op_un_eid = n.op_un_eid;
    c->op_aug_eid = n.op_aug_eid;
    c->op_eq_lhs_eid = n.op_eq_lhs_eid;
    c->op_eq_rhs_eid = n.op_eq_rhs_eid;
    c->op_move_eid = n.op_move_eid;
    c->parenless = n.parenless;
    c->class_conversion = n.class_conversion;
    c->agg_conv_spill = n.agg_conv_spill;
    c->alias_literal = n.alias_literal;
    c->is_mutable = n.is_mutable;
    c->unmunged_type = n.unmunged_type;
    c->returned_param = n.returned_param;
    c->zero_tail_ok = n.zero_tail_ok;
    c->tmpl_value_param = n.tmpl_value_param;
    c->is_virtual = n.is_virtual;
    c->out_of_line = n.out_of_line;
    c->is_pure = n.is_pure;
    c->is_deleted = n.is_deleted;
    c->is_foreign = n.is_foreign;
    c->bypass_virtual = n.bypass_virtual;
    c->default_move_init = n.default_move_init;
    c->default_swap_init = n.default_swap_init;
    c->construction_init = n.construction_init;
    c->ambiguous_group = n.ambiguous_group;
    c->ambiguous_decl = n.ambiguous_decl;
    c->misplaced_dim_tok = n.misplaced_dim_tok;
    c->infer_ref = n.infer_ref;
    c->quiet_diag = n.quiet_diag;
    c->require_homogeneous = n.require_homogeneous;
    c->non_completing = n.non_completing;
    c->qualifier = n.qualifier;
    c->qualifier_toks = n.qualifier_toks;
    c->global_qualified = n.global_qualified;
    c->type_params = n.type_params;
    c->type_param_toks = n.type_param_toks;
    // The constraints ride the clone: a class template nested in a class template
    // re-registers per flavor from its clone, arms and all.
    c->spec = cloneSpec(n.spec.get());
    for (auto const& sp : n.type_param_specs) c->type_param_specs.push_back(cloneSpec(sp.get()));
    c->tmpl_args = n.tmpl_args;
    c->tmpl_arg_toks = n.tmpl_arg_toks;
    c->param_types = n.param_types;
    c->captures = n.captures;
    c->overload_frames = n.overload_frames;
    c->lazy_body = n.lazy_body;
    c->capture_types = n.capture_types;
    c->self_entry_id = n.self_entry_id;
    for (auto const& d : n.dim_exprs)
        c->dim_exprs.push_back(d ? cloneNode(*d) : nullptr);
    for (auto const& ch : n.children)
        c->children.push_back(ch ? cloneNode(*ch) : nullptr);
    for (auto const& p : n.params)
        c->params.push_back(p ? cloneNode(*p) : nullptr);
    for (auto const& a : n.field_aliases)
        c->field_aliases.push_back(a ? cloneNode(*a) : nullptr);
    return c;
}

}  // namespace parse
