// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
// DESCRIPTION: Verilator: Resolve module/signal name references
//
// Code available from: https://verilator.org
//
//*************************************************************************
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of either the GNU Lesser General Public License Version 3
// or the Perl Artistic License Version 2.0.
// SPDX-FileCopyrightText: 2003-2026 Wilson Snyder
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0
//
//*************************************************************************
// NO EDITS: Don't replace or delete nodes, as the parser symbol table
//           has pointers into the ast tree.
//
// LINK TRANSFORMATIONS:
//      Top-down traversal
//          Cells:
//              Read module if needed
//              Link to module that instantiates it
//*************************************************************************

#include "V3PchAstNoMT.h"  // VL_MT_DISABLED_CODE_UNIT

#include "V3LinkCells.h"

#include "V3Control.h"
#include "V3Graph.h"
#include "V3Os.h"
#include "V3Param.h"
#include "V3Parse.h"
#include "V3Stats.h"
#include "V3SymTable.h"

#include <unordered_map>
#include <unordered_set>
#include <vector>

VL_DEFINE_DEBUG_FUNCTIONS;

//######################################################################
// Graph subclasses

class LinkCellsGraph final : public V3Graph {
public:
    LinkCellsGraph() = default;
    ~LinkCellsGraph() override = default;
    void loopsMessageCb(V3GraphVertex* vertexp, V3EdgeFuncP edgeFuncp) override;
};

class LinkCellsVertex final : public V3GraphVertex {
    VL_RTTI_IMPL(LinkCellsVertex, V3GraphVertex)
    AstNodeModule* const m_modp;  // Module this vertex represents

public:
    LinkCellsVertex(V3Graph* graphp, AstNodeModule* modp)
        : V3GraphVertex{graphp}
        , m_modp{modp} {}
    ~LinkCellsVertex() override = default;
    AstNodeModule* modp() const VL_MT_STABLE { return m_modp; }
    string name() const override VL_MT_STABLE { return cvtToHex(modp()) + ' ' + modp()->name(); }
    FileLine* fileline() const override { return modp()->fileline(); }
    // Recursive modules get space for maximum recursion
    uint32_t rankAdder() const override {
        return m_modp->recursiveClone() ? (1 + v3Global.opt.moduleRecursionDepth()) : 1;
    }
};

class LibraryVertex final : public V3GraphVertex {
    VL_RTTI_IMPL(LibraryVertex, V3GraphVertex)
public:
    explicit LibraryVertex(V3Graph* graphp)
        : V3GraphVertex{graphp} {}
    ~LibraryVertex() override = default;
    string name() const override VL_MT_STABLE { return "*LIBRARY*"; }
};

class CellEdge final : public V3GraphEdge {
    VL_RTTI_IMPL(CellEdge, V3GraphEdge)
    AstCell* const m_cellp;  // Cell this edge represents

public:
    CellEdge(V3Graph* graphp, V3GraphVertex* fromp, V3GraphVertex* top, int weight, bool cutable,
             AstCell* cellp)
        : V3GraphEdge{graphp, fromp, top, weight, cutable}
        , m_cellp{cellp} {}
    AstCell* cellp() const { return m_cellp; }
    string name() const override VL_MT_STABLE {
        return cellp() ? cvtToHex(cellp()) + ' ' + cellp()->name() : "";
    }
};

void LinkCellsGraph::loopsMessageCb(V3GraphVertex* vertexp, V3EdgeFuncP edgeFuncp) {
    if (const LinkCellsVertex* const vvertexp = vertexp->cast<LinkCellsVertex>()) {
        vvertexp->modp()->v3warn(E_UNSUPPORTED,
                                 "Unsupported: Recursive multiple modules (module instantiates "
                                 "something leading back to itself): "
                                     << vvertexp->modp()->prettyNameQ() << '\n'
                                     << vvertexp->modp()->warnMore()
                                     << "... note: self-recursion (module instantiating itself "
                                        "directly) is supported.");
        V3Error::abortIfErrors();
    } else {  // Everything should match above, but...
        v3fatalSrc("Recursive instantiations");
    }
}

//######################################################################
// Link state, as a visitor of each AstNode

// State to pass between config parsing and cell linking visitors.
struct LinkCellsState final {
    // Set of possible top module names from command line and configs
    std::vector<std::pair<std::string, std::string>> m_designs;
    // Default library lists to search
    std::vector<std::string> m_liblistDefault;
    // Library lists for specific cells
    std::unordered_map<std::string, std::vector<std::string>> m_liblistCell;
    // Use list for specific cells (libname, cellname)
    std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>>
        m_uselistCell;
    // Library lists for specific insts
    std::unordered_map<std::string, std::vector<std::string>> m_liblistInst;
    // Use list for specific insts (libname, cellname)
    std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>>
        m_uselistInst;
};

class LinkConfigsVisitor final : public VNVisitor {
    // STATE
    LinkCellsState& m_state;  // Context for linking cells
    bool m_isTop = false;  // Whether we're in the top-level config
    bool m_isDefault = false;  // Whether we're currently in a default clause
    string m_cell;  // Current cell being processed
    string m_hierInst;  // Current hierarchical instance being processed
    AstDot* m_dotp = nullptr;  // Current dot being processed

    // VISITORS
    void visit(AstConfig* nodep) override {
        VL_RESTORER(m_isTop);
        const auto& fullName
            = std::pair<std::string, std::string>{nodep->libname(), nodep->configname()};
        m_isTop = std::find(m_state.m_designs.begin(), m_state.m_designs.end(), fullName)
                  != m_state.m_designs.end();
        m_state.m_designs.erase(
            std::remove(m_state.m_designs.begin(), m_state.m_designs.end(), fullName),
            m_state.m_designs.end());
        iterateChildren(nodep);
        VL_DO_DANGLING(pushDeletep(nodep->unlinkFrBack()), nodep);
    }

    void visit(AstConfigCell* nodep) override {
        if (m_isTop) m_state.m_designs.emplace_back(nodep->libname(), nodep->cellname());
    }

    void visit(AstConfigRule* nodep) override {
        if (!nodep->cellp()) {
            VL_RESTORER(m_isDefault);
            m_isDefault = true;
            iterateAndNextNull(nodep->usep());
        } else if (nodep->isCell()) {
            VL_RESTORER_CLEAR(m_cell);
            m_cell = nodep->cellp()->name();
            iterateAndNextNull(nodep->usep());
        } else {
            VL_RESTORER_COPY(m_hierInst);
            {
                VL_RESTORER(m_dotp);
                m_dotp = VN_AS(nodep->cellp(), Dot);
                iterateAndNextNull(nodep->cellp());
            }
            iterateAndNextNull(nodep->usep());
        }
    }

    void visit(AstDot* nodep) override { iterateChildren(nodep); }

    void visit(AstParseRef* nodep) override {
        if (m_isDefault) {
            m_state.m_liblistDefault.emplace_back(nodep->name());
        } else if (!m_cell.empty()) {
            m_state.m_liblistCell[m_cell].emplace_back(nodep->name());
        } else if (m_dotp) {
            m_hierInst += m_hierInst.empty() ? nodep->name() : '.' + nodep->name();
        } else if (!m_hierInst.empty()) {
            m_state.m_liblistInst[m_hierInst].emplace_back(nodep->name());
        }
    }

    void visit(AstConfigUse* nodep) override {
        if (nodep->isConfig()) {
            nodep->v3warn(E_UNSUPPORTED, "Unsupported: hierarchical config rule");
        } else if (!m_cell.empty()) {
            m_state.m_uselistCell[m_cell].emplace_back(nodep->libname(), nodep->cellname());
        } else if (m_dotp) {
            m_hierInst += m_hierInst.empty() ? nodep->name() : '.' + nodep->name();
        } else if (!m_hierInst.empty()) {
            m_state.m_uselistInst[m_hierInst].emplace_back(nodep->libname(), nodep->cellname());
        }
    }

    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    // CONSTRUCTORS
    LinkConfigsVisitor(AstNetlist* nodep, LinkCellsState& state)
        : m_state{state} {
        // Initialize top module from command line option
        if (!m_state.m_designs.size() && !v3Global.opt.topModule().empty()) {
            m_state.m_designs.emplace_back(v3Global.opt.work(), v3Global.opt.topModule());
        }
        iterate(nodep);
    }
};

class LinkCellsVisitor final : public VNVisitor {
    // NODE STATE
    //  Entire netlist:
    //   AstNodeModule::user1p()        // V3GraphVertex*    Vertex describing this module
    //   AstNodeModule::user2p()        // AstNodeModule*    clone used for de-recursing
    //   AstCell::user1p()              // ==V3NodeModule* if done, != if unprocessed
    //   AstCell::user2()               // bool   clone renaming completed
    //  Allocated across all readFiles in V3Global::readFiles:
    //   AstNode::user4p()      // VSymEnt*    Package and typedef symbol names
    const VNUser1InUse m_inuser1;
    const VNUser2InUse m_inuser2;

    // STATE
    VInFilter* const m_filterp;  // Parser filter
    LinkCellsState& m_state;  // State for linking cells

    // Bind to instances
    struct BindComp final {
        std::string name;  // Name of the path component
        AstNodeExpr* selp;  // Index, or nullptr
    };
    struct BindCond final {
        std::string genvar;  // Genvar of a generate loop around the instance
        AstNodeExpr* indexp;  // Index the genvar must have
    };
    struct BindStep final {
        AstCell* cellp;  // Instance on the path
        AstNodeModule* modp;  // Its module
        std::vector<BindCond> conds;  // Generate loops between the previous instance and it
    };
    using BindWalk = std::vector<BindStep>;
    struct BindBound final {
        AstGenIf* ifp;  // Generate if with the bound instances
        const AstNode* targetp;  // Parsed path that introduced these instances
        std::set<const AstCell*> targetps;  // Target instances
    };
    std::map<const AstNodeModule*, std::vector<BindBound>> m_bindBounds;  // Per target module
    int m_bindNum = 0;  // Number of bind targets, for parameter names
    bool m_bindArray = false;  // Bind target names an instance array

    // Below state needs to be preserved between each module call.
    AstNodeModule* m_modp = nullptr;  // Current module
    AstPackage* m_pkgp = nullptr;  // Package being visited, which is or contains m_modp
    AstVar* m_varp = nullptr;  // Current variable
    bool m_fromBind = false;  // Visiting cells inserted by a bind directive
    VSymGraph m_mods;  // Symbol table of all module names
    std::unordered_map<string, AstPackage*> m_packages;  // Packages table
    std::unordered_set<string> m_autoLoaded;  // Names already searched for on disk
    LinkCellsGraph m_graph;  // Linked graph of all cell interconnects
    LibraryVertex* m_libVertexp = nullptr;  // Vertex at root of all libraries
    const V3GraphVertex* m_topVertexp = nullptr;  // Vertex of top module
    std::unordered_set<string> m_declfnWarned;  // Files we issued DECLFILENAME on
    std::set<AstCell*> m_upperCells;  // Parent instances pruned after resolving bind paths
    string m_origTopModuleName;  // original name of the top module
    int m_modDepth = 0;  // Depth of the current module
    uint64_t m_statModsScanned = 0;  // Modules examined by readModNames

    // METHODS
    V3GraphVertex* vertex(AstNodeModule* nodep) {
        // Return corresponding vertex for this module
        if (!nodep->user1p()) nodep->user1p(new LinkCellsVertex{&m_graph, nodep});
        return nodep->user1u().toGraphVertex();
    }
    void newEdge(V3GraphVertex* fromp, V3GraphVertex* top, int weight, bool cuttable) {
        const V3GraphEdge* const edgep = new V3GraphEdge{&m_graph, fromp, top, weight, cuttable};
        UINFO(9, "    newEdge " << edgep << " " << fromp->name() << " -> " << top->name());
    }
    void cellEdge(V3GraphVertex* fromp, V3GraphVertex* top, int weight, bool cuttable,
                  AstCell* cellp) {
        const V3GraphEdge* const edgep
            = new CellEdge{&m_graph, fromp, top, weight, cuttable, cellp};
        UINFO(9, "    cellEdge " << edgep << " " << fromp->name() << " -> " << top->name());
    }
    void insertModInLib(const string& name, const string& libname, AstNodeModule* nodep) {
        // Be able to find the module under it's library using the name it was given
        VSymEnt* libSymp = m_mods.rootp()->findIdFlat(libname);
        if (!libSymp)
            libSymp = m_mods.rootp()->insert(libname, new VSymEnt{&m_mods, v3Global.rootp()});
        libSymp->insert(name, new VSymEnt{&m_mods, nodep});
    }
    void insertModInGlobalLib(const string& name, AstNodeModule* nodep) {
        insertModInLib(name, "__GLOBAL", nodep);
    }

    AstNodeModule* findModuleLibSym(const string& modName, const string& libname) {
        // Given module name and library name, find within that exact library
        VSymEnt* const libSymp = m_mods.rootp()->findIdFallback(libname);
        if (!libSymp) return nullptr;
        const VSymEnt* const foundp = libSymp->findIdFallback(modName);
        return foundp ? VN_AS(foundp->nodep(), NodeModule) : nullptr;
    }
    AstNodeModule* findModuleGlobalSym(const string& modName) {
        return findModuleLibSym(modName, "__GLOBAL");
    }

    AstNodeModule* findModuleSym(const string& modName, const string& libname) {
        // Given module and library to start search in, resolve using config library choices
        AstNodeModule* foundp;
        const std::string fullName = libname + "." + modName;
        // First search cell-specific use list
        const auto itCellUseList = m_state.m_uselistCell.find(fullName);
        if (itCellUseList != m_state.m_uselistCell.end()) {
            for (auto const& u : itCellUseList->second) {
                foundp = findModuleLibSym(u.second, u.first);
                if (foundp) return foundp;
            }
        }
        // Then search cell-specific library list
        const auto itCellLibList = m_state.m_liblistCell.find(fullName);
        if (itCellLibList != m_state.m_liblistCell.end()) {
            for (auto const& l : itCellLibList->second) {
                foundp = findModuleLibSym(modName, l);
                if (foundp) return foundp;
            }
        }
        // Then search IEEE config default liblist
        for (auto const& l : m_state.m_liblistDefault) {
            foundp = findModuleLibSym(modName, l);
            if (foundp) return foundp;
        }
        // Then search local library
        foundp = findModuleLibSym(modName, libname);
        if (foundp) return foundp;
        // Then search global
        foundp = findModuleGlobalSym(modName);
        return foundp;
    }

    void autoLoad(AstNode* nodep, const string& name) {
        // Read <name> from the library search path, at most once per name. Modules and
        // packages are separate name spaces, so a miss in one does not mean it was not read.
        if (!m_autoLoaded.emplace(name).second) return;
        // The parser appends, so only modules after the current last one are new
        AstNodeModule* const lastModp = VN_AS(v3Global.rootp()->modulesp()->lastp(), NodeModule);
        // If file not found, make AstNotFoundModule, rather than error out.
        // We'll throw the error when we know the module will really be needed.
        V3Parse parser{v3Global.rootp(), m_filterp};
        // true below -> other simulators treat modules in link-found files as library cells
        parser.parseFile(nodep->fileline(), AstNode::prettyName(name), true, false,
                         m_modp->libname(), "", name);
        V3Error::abortIfErrors();
        // We've read new modules, grab new pointers to their names
        readModNames(VN_AS(lastModp->nextp(), NodeModule));
    }

    AstNodeModule* resolveModule(AstNode* nodep, const string& modName, const string& libname) {
        AstNodeModule* modp = findModuleSym(modName, libname);
        if (!modp) {
            autoLoad(nodep, modName);
            // Check again
            modp = findModuleSym(modName, libname);
            if (!modp) {
                // Only reached when the file was found but declared no such module,
                // otherwise parseFile created an AstNotFoundModule for us
                nodep->v3error("Can't resolve module reference: '" << AstNode::prettyName(modName)
                                                                   << "'");
            }
        }
        return modp;
    }

    AstPackage* resolvePackage(AstNode* nodep, const string& name) {
        auto it = m_packages.find(name);
        if (it != m_packages.end()) return it->second;
        autoLoad(nodep, name);
        it = m_packages.find(name);
        return it != m_packages.end() ? it->second : nullptr;
    }

    static void removeLibFlag() {
        // If the only NodeModules are in libraries, then presumably user
        // wants to check the library, so clear library flag
        if (!v3Global.opt.topModule().empty()) return;
        for (AstNodeModule* const nodep : v3Global.rootp()->modulespList()) {
            if (!nodep->inLibrary()) return;
        }
        for (AstNodeModule* const nodep : v3Global.rootp()->modulespList()) {
            nodep->inLibrary(false);
        }
    }

    AstCell* findCellByHier(AstNetlist* nodep, const std::string& hierPath) {
        std::stringstream ss(hierPath);
        std::string top;
        bool topFound = false;
        std::getline(ss, top, '.');
        for (auto const& pair : m_state.m_designs) {
            if (top == pair.second) {
                topFound = true;
                break;
            }
        }
        if (!topFound) {
            nodep->v3error("Can't find top-level module for instance path: '" << hierPath << "'");
            V3Error::abortIfErrors();
            return nullptr;
        }

        const V3GraphVertex* vtxp = m_topVertexp;
        const CellEdge* finalEdgep = nullptr;
        std::string seg;
        while (std::getline(ss, seg, '.')) {
            finalEdgep = nullptr;
            for (const V3GraphEdge& edge : vtxp->outEdges()) {
                if (const CellEdge* const cedgep = edge.cast<CellEdge>()) {
                    if (cedgep->cellp()->name() == seg) {
                        vtxp = cedgep->top();
                        finalEdgep = cedgep;
                        break;
                    }
                }
            }
            if (!finalEdgep) return nullptr;
        }

        return finalEdgep->cellp();
    }

    void assignParamNumbers(AstPin* const firstPinp) {
        for (AstPin* const pinp : VNList<AstPin>{firstPinp}) {
            pinp->param(true);
            if (pinp->name() == "") pinp->name("__paramNumber" + cvtToStr(pinp->pinNum()));
        }
    }

    // VISITORS
    void visit(AstNetlist* nodep) override {
        readModNames(nodep->modulesp());
        iterateChildren(nodep);

        for (AstCell* const cellp : m_upperCells) pushDeletep(cellp->unlinkFrBack());
        m_upperCells.clear();

        // Replace instance module pointers based on config
        AstNodeModule* modp = nullptr;
        AstCell* cellp = nullptr;

        // Search liblists for each instance
        for (auto const& pair : m_state.m_liblistInst) {
            cellp = findCellByHier(nodep, pair.first);
            if (!cellp) continue;
            for (auto const& libname : pair.second) {
                modp = findModuleLibSym(cellp->modName(), libname);
                if (modp) {
                    cellp->modp(modp);
                    break;
                }
            }
        }

        // Search uselists for each instance
        for (auto const& pair : m_state.m_uselistInst) {
            cellp = findCellByHier(nodep, pair.first);
            for (auto const& u : pair.second) {
                modp = findModuleLibSym(u.second, u.first);
                if (modp) {
                    cellp->modp(modp);
                    break;
                }
            }
        }

        // Find levels in graph
        m_graph.removeRedundantEdgesMax(&V3GraphEdge::followAlwaysTrue);
        if (dumpGraphLevel()) m_graph.dumpDotFilePrefixed("linkcells");
        m_graph.rank();
        for (V3GraphVertex& vtx : m_graph.vertices()) {
            if (const LinkCellsVertex* const vvertexp = vtx.cast<LinkCellsVertex>()) {
                AstNodeModule* const vmodp = vvertexp->modp();
                vmodp->level(vvertexp->rank());
            }
        }
        m_graph.rankMin();
        for (V3GraphVertex& vtx : m_graph.vertices()) {
            if (const LinkCellsVertex* const vvertexp = vtx.cast<LinkCellsVertex>()) {
                // +1 so we leave level 1 for the new wrapper we'll make in a moment
                AstNodeModule* const vmodp = vvertexp->modp();
                vmodp->depth(vvertexp->rank() + 1);
            }
        }
        if (v3Global.opt.topModule() != "" && !m_topVertexp) {
            VSpellCheck spell;
            for (V3GraphVertex& vtx : m_graph.vertices()) {
                if (const LinkCellsVertex* const vvertexp = vtx.cast<LinkCellsVertex>()) {
                    AstNodeModule* const vmodp = vvertexp->modp();
                    if (VN_IS(vmodp, Module)) spell.pushCandidate(vmodp->prettyName());
                }
            }
            const string suggest
                = spell.bestCandidateMsg(AstNode::prettyName(v3Global.opt.topModule()));
            v3error("Specified --top-module '"
                    << AstNode::prettyName(v3Global.opt.topModule())
                    << "' was not found in design.\n"
                    << (suggest.empty() ? "" : V3Error::warnMore() + suggest));
        }
    }
    void visit(AstNodeModule* nodep) override {
        // Module: Pick up modnames, so we can resolve cells later
        VL_RESTORER(m_modDepth);
        VL_RESTORER(m_modp);
        VL_RESTORER(m_pkgp);
        {
            // For nested modules/classes, child below parent
            if (m_modp) newEdge(vertex(m_modp), vertex(nodep), 1, false);
            m_modp = nodep;
            if (AstPackage* const pkgp = VN_CAST(nodep, Package)) m_pkgp = pkgp;
            // Need vertex to levelize even if no edges
            vertex(m_modp);
            ++m_modDepth;
            UINFO(4, "Link Module: " << nodep);
            if (nodep->fileline()->filebasenameNoExt() != nodep->prettyName()
                && !v3Global.opt.isLibraryFile(nodep->fileline()->filename(), nodep->libname())
                && !VN_IS(nodep, NotFoundModule) && !nodep->recursiveClone()
                && !nodep->isDollarUnit() && !nodep->isConstPool() && m_modDepth == 1) {
                // We only complain once per file, otherwise library-like files
                // have a huge mess of warnings
                const auto itFoundPair = m_declfnWarned.insert(nodep->fileline()->filename());
                if (itFoundPair.second) {
                    nodep->v3warn(DECLFILENAME, "Filename '"
                                                    << nodep->fileline()->filebasenameNoExt()
                                                    << "' does not match " << nodep->typeName()
                                                    << " name: " << nodep->prettyNameQ());
                }
            }
            if (VN_IS(nodep, Iface) || VN_IS(nodep, Package)) {
                nodep->inLibrary(true);  // Interfaces can't be at top, unless asked
            }

            auto const& fullName
                = std::pair<std::string, std::string>(nodep->libname(), nodep->name());
            const bool topMatch
                = std::find(m_state.m_designs.begin(), m_state.m_designs.end(), fullName)
                  != m_state.m_designs.end();
            if (topMatch) {
                m_topVertexp = vertex(nodep);
                UINFO(2, "Link --top-module: " << nodep);
                nodep->inLibrary(false);  // Safer to make sure it doesn't disappear
            }
            if (v3Global.opt.topModule().empty()
                    ? nodep->inLibrary()  // Library cells are lower
                    : !topMatch) {  // Any non-specified module is lower
                // Put under a fake vertex so that the graph ranking won't indicate
                // this is a top level module
                if (!m_libVertexp) m_libVertexp = new LibraryVertex{&m_graph};
                newEdge(m_libVertexp, vertex(nodep), 1, false);
            }
            // Note AstBind also has iteration on cells
            iterateChildren(nodep);
            nodep->checkTree();
        }
    }

    void visit(AstIfaceRefDType* nodep) override {
        // Cell: Resolve its filename.  If necessary, parse it.
        UINFO(4, "Link IfaceRef: " << nodep);
        // Use findIdUpward instead of findIdFlat; it doesn't matter for now
        // but we might support modules-under-modules someday.
        // A reference made for a cell already has the cell's module, and by name may be a
        // recursive clone not yet in the symbol table
        if (!nodep->cellp()) {
            if (AstNodeModule* const modp
                = resolveModule(nodep, nodep->ifaceName(), m_modp->libname())) {
                if (VN_IS(modp, Iface)) {
                    // Track module depths, so can sort list from parent down to children
                    if (!nodep->isVirtual()) newEdge(vertex(m_modp), vertex(modp), 1, false);
                    nodep->ifacep(VN_AS(modp, Iface));
                } else if (VN_IS(modp, NotFoundModule)) {  // Will error out later
                } else {
                    nodep->v3error("Non-interface used as an interface: "
                                   << nodep->ifaceNameQ() << "\n"
                                   << nodep->warnMore()
                                          + "... Perhaps intended an instantiation but "
                                            "are missing parenthesis (IEEE 1800-2023 23.3.2)?");
                }
            }
        }
        iterateChildren(nodep);
        assignParamNumbers(nodep->paramsp());
        // Parser didn't know what was interface, resolve now
        // For historical reasons virtual interface reference variables remain VARs
        if (m_varp && !nodep->isVirtual()) m_varp->setIfaceRef();
        // Note cannot do modport resolution here; modports are allowed underneath generates
        UINFO(4, "Link IfaceRef done: " << nodep);
    }

    void visit(AstPackageExport* nodep) override {
        // Package Export: We need to do the package before the use of a package
        iterateChildren(nodep);
        if (!nodep->packagep()) {
            nodep->packagep(resolvePackage(nodep, nodep->pkgName()));
            if (!nodep->packagep()) {
                nodep->v3error("Export package not found: " << nodep->prettyPkgNameQ());
                return;
            }
        }
        newEdge(vertex(m_modp), vertex(nodep->packagep()), 1, false);
    }
    void visit(AstPackageImport* nodep) override {
        // Package Import: We need to do the package before the use of a package
        iterateChildren(nodep);
        if (!nodep->packagep()) {
            nodep->packagep(resolvePackage(nodep, nodep->pkgName()));
            // If not found, V3LinkDot will report errors
            if (!nodep->packagep()) {
                nodep->v3error("Import package not found: " << nodep->prettyPkgNameQ());
                return;
            }
        }
        // Except within the package itself (e.g. a file included into the package imports it)
        if (nodep->packagep() != m_pkgp) {
            newEdge(vertex(m_modp), vertex(nodep->packagep()), 1, false);
        }
    }

    // Bind to instances (IEEE 1800-2023 23.11). The bound instances are added to the module
    // of the target instance under a generate if on a parameter, which only the instances on
    // the path to the target set.

    // Split the bind target into path components, false if not supported
    static bool bindComps(AstNode* nodep, std::vector<BindComp>& comps) {
        if (AstDot* const dotp = VN_CAST(nodep, Dot)) {
            return bindComps(dotp->lhsp(), comps) && bindComps(dotp->rhsp(), comps);
        }
        if (const AstParseRef* const refp = VN_CAST(nodep, ParseRef)) {
            comps.push_back({refp->name(), nullptr});
            return true;
        }
        if (AstSelBit* const selp = VN_CAST(nodep, SelBit)) {
            if (const AstParseRef* const refp = VN_CAST(selp->fromp(), ParseRef)) {
                comps.push_back({refp->name(), selp->bitp()});
                return true;
            }
        }
        return false;
    }
    // Find the instances named by comps[idx] and up, under itemsp of modp
    void bindFind(AstNodeModule* modp, AstNode* itemsp, const std::vector<BindComp>& comps,
                  size_t idx, BindWalk& walk, std::vector<BindCond>& conds,
                  std::vector<BindWalk>& walks) {
        const BindComp& comp = comps[idx];
        const bool last = idx + 1 == comps.size();
        for (AstNode* itemp = itemsp; itemp; itemp = itemp->nextp()) {
            if (AstGenIf* const ifp = VN_CAST(itemp, GenIf)) {
                bindFind(modp, ifp->thensp(), comps, idx, walk, conds, walks);
                bindFind(modp, ifp->elsesp(), comps, idx, walk, conds, walks);
            } else if (AstGenCase* const casep = VN_CAST(itemp, GenCase)) {
                for (AstGenCaseItem* const citemp : casep->itemspList()) {
                    bindFind(modp, citemp->itemsp(), comps, idx, walk, conds, walks);
                }
            } else if (AstGenBlock* const blockp = VN_CAST(itemp, GenBlock)) {
                if (blockp->name().empty()) {
                    bindFind(modp, blockp->itemsp(), comps, idx, walk, conds, walks);
                    continue;
                }
                if (blockp->name() != comp.name || last) continue;
                if (AstGenFor* const forp = blockp->genforp()) {
                    const AstAssign* const initp = VN_CAST(forp->initsp(), Assign);
                    if (!comp.selp || !initp) continue;
                    conds.push_back({initp->lhsp()->name(), comp.selp});
                    bindFind(modp, forp->itemsp(), comps, idx + 1, walk, conds, walks);
                    conds.pop_back();
                } else if (!comp.selp) {
                    bindFind(modp, blockp->itemsp(), comps, idx + 1, walk, conds, walks);
                }
            } else if (AstCell* const cellp = VN_CAST(itemp, Cell)) {
                if (cellp->name() != comp.name) continue;
                if (comp.selp && !cellp->rangep()) continue;
                if (comp.selp && cellp->rangep()->nextp()) {
                    m_bindArray = true;
                    continue;
                }
                AstNodeModule* const cellModp
                    = cellp->modp() ? cellp->modp()
                                    : resolveModule(cellp, cellp->modName(), modp->libname());
                if (!cellModp) continue;
                walk.push_back({cellp, cellModp, conds});
                // An element of an instance array, no genvar
                if (comp.selp) walk.back().conds.push_back({"", comp.selp});
                if (last) {
                    walks.push_back(walk);
                } else {
                    std::vector<BindCond> cellConds;
                    bindFind(cellModp, cellModp->stmtsp(), comps, idx + 1, walk, cellConds, walks);
                }
                walk.pop_back();
            }
        }
    }
    static void bindAddParam(AstNodeModule* modp, const std::string& name, VBasicDTypeKwd kwd) {
        for (AstNode* const stmtp : modp->stmtspList()) {
            if (VN_IS(stmtp, Var) && stmtp->name() == name) return;
        }
        FileLine* const fl = modp->fileline();
        AstVar* const varp = new AstVar{fl, VVarType::GPARAM, name, VFlagChildDType{},
                                        new AstBasicDType{fl, kwd}};
        varp->isInternal(true);  // Named overrides from bind paths only
        varp->ansi(true);  // Overridable also in a module with a parameter port list
        if (kwd == VBasicDTypeKwd::BIT) {
            varp->valuep(new AstConst{fl, AstConst::BitFalse{}});
        } else {
            varp->valuep(new AstConst{fl, AstConst::Signed32{}, 0});
        }
        modp->addStmtsp(varp);
    }
    static AstPin* bindAddPin(AstCell* cellp, const std::string& name, AstNodeExpr* exprp) {
        // "()" is parsed as one empty pin
        if (cellp->paramsp() && !cellp->paramsp()->nextp() && cellp->paramsp()->name() == ""
            && !cellp->paramsp()->exprp()) {
            cellp->paramsp()->unlinkFrBack()->deleteTree();
        }
        AstPin* const pinp = new AstPin{cellp->fileline(), 0, name, exprp};
        pinp->param(true);
        cellp->addParamsp(pinp);
        return pinp;
    }
    using BindEffects = std::map<std::pair<AstNodeModule*, bool>, int>;
    void bindApply(AstBind* nodep, AstNode* targetp, const BindWalk& walk, int origin,
                   int globalOrigin) {
        FileLine* const fl = nodep->fileline();
        const int path = ++m_bindNum;
        const std::string activeName = "__Vbind" + cvtToStr(path);
        const std::string pathName = activeName + "_path";
        for (size_t i = 0; i < walk.size(); ++i) {
            const BindStep& step = walk[i];
            AstNodeExpr* activep = nullptr;
            if (i > 0) activep = new AstParseRef{fl, pathName};
            for (size_t c = 0; c < step.conds.size(); ++c) {
                const BindCond& cond = step.conds[c];
                AstNodeExpr* indexp = nullptr;
                if (i == 0) {
                    indexp = cond.indexp->cloneTree(false);
                } else {
                    // The index is evaluated in the module of the bind, and passed down
                    const std::string name = activeName + "_i" + cvtToStr(i) + "_" + cvtToStr(c);
                    for (size_t j = 0; j < i; ++j) {
                        bindAddParam(walk[j].modp, name, VBasicDTypeKwd::INT);
                        bindAddPin(walk[j].cellp, name,
                                   j == 0 ? cond.indexp->cloneTree(false)
                                          : static_cast<AstNodeExpr*>(new AstParseRef{fl, name}));
                    }
                    indexp = new AstParseRef{fl, name};
                }
                // V3Param replaces the AstLambdaArgRef with the index of the element
                AstNodeExpr* const lhsp
                    = cond.genvar.empty()
                          ? static_cast<AstNodeExpr*>(
                                new AstLambdaArgRef{fl, V3Param::BIND_ELEM_NAME, true})
                          : static_cast<AstNodeExpr*>(new AstParseRef{fl, cond.genvar});
                AstNodeExpr* const eqp = new AstEq{fl, lhsp, indexp};
                activep = activep ? new AstLogAnd{fl, activep, eqp} : eqp;
            }
            if (!activep) activep = new AstConst{fl, AstConst::BitTrue{}};
            // Only the last instance enables the bound cells. Intermediate instances
            // forward the selection to their children.
            const std::string& name = i + 1 == walk.size() ? activeName : pathName;
            bindAddParam(step.modp, name, VBasicDTypeKwd::BIT);
            AstPin* const pinp = bindAddPin(step.cellp, name, activep);
            if (i == 0) pinp->bindOrigin(origin);
        }
        AstNodeModule* const targetModp = walk.back().modp;
        // A directive can reach several instances of this module. Only share its own
        // cells: independently written declarations may have different names or bindings.
        for (BindBound& bound : m_bindBounds[targetModp]) {
            if (bound.ifp->bindOrigin() != globalOrigin || bound.targetp != targetp
                || bound.targetps.count(walk.back().cellp)) {
                continue;
            }
            bound.ifp->condp(new AstLogOr{fl, bound.ifp->condp()->unlinkFrBack(),
                                          new AstParseRef{fl, activeName}});
            bound.targetps.insert(walk.back().cellp);
            return;
        }
        AstGenIf* const ifp = new AstGenIf{fl, new AstParseRef{fl, activeName},
                                           nodep->cellsp()->cloneTree(true), nullptr};
        ifp->bindOrigin(globalOrigin);
        // The AstBind is deleted after this visitor
        m_bindBounds[targetModp].push_back({ifp, targetp, {walk.back().cellp}});
        targetModp->addStmtsp(ifp);
        VL_RESTORER(m_modp);
        m_modp = targetModp;
        iterateAndNextNull(ifp->thensp());
    }

    // A partition may no longer contain the module that selected this directive.
    // Identify its source independently of the order in which subruns read modules.
    string hierBindKey(const AstBind* nodep) const {
        string key = m_modp->libname() + ":" + m_modp->origName() + ":" + nodep->cellsp()->name();
        for (const FileLine* fl = nodep->fileline(); fl; fl = fl->parent()) {
            key += ":" + V3Os::filenameRealPath(fl->filename()) + ":" + cvtToStr(fl->firstLineno())
                   + ":" + cvtToStr(fl->firstColumn());
        }
        return VHashSha512{key}.digestSymbol24();
    }

    void bindTarget(AstBind* nodep, AstNode* pathp, BindEffects& effects) {
        // Bind: Has cells underneath that need to be put into the new
        // module, and cells which need resolution
        UINFO(4, "Link Bind: " << nodep);
        std::vector<BindComp> comps;
        if (!bindComps(pathp, comps)) {
            pathp->v3warn(E_UNSUPPORTED, "Unsupported: bind target");
            return;
        }
        BindWalk walk;
        std::vector<BindCond> conds;
        std::vector<BindWalk> walks;
        m_bindArray = false;
        // The path starts in the module of the bind, or with the name of a module
        AstNodeModule* rootModp = m_modp;
        bindFind(rootModp, rootModp->stmtsp(), comps, 0, walk, conds, walks);
        if (walks.empty() && comps.size() > 1 && !comps[0].selp) {
            rootModp = comps[0].name == m_modp->name()
                           ? m_modp
                           : findModuleSym(comps[0].name, m_modp->libname());
            if (rootModp) bindFind(rootModp, rootModp->stmtsp(), comps, 1, walk, conds, walks);
        }
        // "bind <module> : <instances>" selects the instances of the module
        if (!nodep->name().empty()) {
            walks.erase(std::remove_if(walks.begin(), walks.end(),
                                       [&](const BindWalk& walk) {
                                           return walk.back().modp->origName() != nodep->name();
                                       }),
                        walks.end());
        }
        const bool moduleTarget = comps.size() == 1 && !comps[0].selp && nodep->name().empty();
        bool generated = false;
        for (AstNode* pp = nodep->aboveLoopp(); pp != m_modp; pp = pp->aboveLoopp()) {
            if (VN_IS(pp, NodeGen)) {
                generated = true;
                break;
            }
        }
        int globalOrigin = 0;
        bool selectedInPlan = false;
        // A directive in an uninstantiated module or interface has no effect, even
        // without a generate. For a nonlocal target, record the origin where the
        // directive appeared so V3Param can check that it was actually elaborated.
        const bool conditional
            = generated || (!m_modp->isDollarUnit() && m_modp->name() != m_origTopModuleName);
        if (conditional
            && ((!walks.empty() && rootModp != m_modp) || (walks.empty() && moduleTarget))) {
            globalOrigin = ++m_bindNum;
            FileLine* const fl = nodep->fileline();
            if (!v3Global.opt.hierBlocks().empty()) {
                selectedInPlan = v3Global.opt.hierBindOrigins().count(hierBindKey(nodep));
            } else {
                const string key = v3Global.opt.hierarchical() ? hierBindKey(nodep) : "";
                nodep->addNextHere(new AstBindOrigin{fl, globalOrigin, key});
            }
        }
        if (!walks.empty() || !moduleTarget) {
            if (!walks.empty()) {
                // V3Param checks that an instance is the target after the generates
                AstBindTarget* const targetp
                    = new AstBindTarget{nodep->fileline(), comps.back().name, m_bindNum + 1,
                                        static_cast<int>(m_bindNum + walks.size()), globalOrigin};
                // Keep the marker beside a directive selected locally by a generate.
                const int origin = generated && !globalOrigin ? m_bindNum + 1 : 0;
                if (origin) {
                    nodep->addNextHere(targetp);
                } else {
                    rootModp->addStmtsp(targetp);
                }
                for (const BindWalk& bindWalk : walks) {
                    // Relative and external generated directives can be selected in different
                    // scopes.
                    const auto key = std::make_pair(bindWalk.back().modp, globalOrigin != 0);
                    targetp->addEffect(effects.emplace(key, m_bindNum + 1).first->second);
                    bindApply(nodep, pathp, bindWalk, origin, selectedInPlan ? 0 : globalOrigin);
                }
            } else if (m_bindArray) {
                nodep->v3warn(E_UNSUPPORTED,
                              "Unsupported: bind to an element of a multidimensional instance"
                              " array");
            } else if (conditional) {
                // Diagnose a missing path only when the directive is elaborated.
                const int id = ++m_bindNum;
                nodep->addNextHere(
                    new AstBindTarget{nodep->fileline(), comps.back().name, id, id});
            } else {
                nodep->v3error("Cannot resolve hierarchical bind target");
            }
            return;
        }
        const std::string name = comps[0].name;

        AstNodeModule* const modp = resolveModule(nodep, name, m_modp->libname());
        if (modp && !modp->verilatorLib()) {
            AstNode* const cellsp = nodep->cellsp()->unlinkFrBackWithNext();
            // Module may have already linked, so need to pick up these new cells
            VL_RESTORER(m_modp);
            VL_RESTORER(m_fromBind);
            m_modp = modp;
            m_fromBind = true;
            // Important that this adds to end, as next iterate assumes does all cells
            if (globalOrigin) {
                FileLine* const fl = nodep->fileline();
                AstGenIf* const ifp
                    = new AstGenIf{fl, new AstConst{fl, AstConst::BitTrue{}}, cellsp, nullptr};
                ifp->bindOrigin(selectedInPlan ? 0 : globalOrigin);
                modp->addStmtsp(ifp);
            } else {
                modp->addStmtsp(cellsp);
            }
            iterateAndNextNull(cellsp);
        }
    }
    void visit(AstBind* nodep) override {
        BindEffects effects;
        for (AstNode* const pathp : nodep->targetspList()) bindTarget(nodep, pathp, effects);
        VL_DO_DANGLING(pushDeletep(nodep->unlinkFrBack()), nodep);
    }

    void visit(AstCell* nodep) override {
        // Cell: Resolve its filename.  If necessary, parse it.
        // Execute only once.  Complication is that cloning may result in
        // user1 being set (for pre-clone) so check if user1() matches the
        // m_mod, if 0 never did it, if !=, it is an unprocessed clone
        const bool cloned = (nodep->user1p() && nodep->user1p() != m_modp);
        if (nodep->user1p() == m_modp) return;  // AstBind and AstNodeModule may call a cell twice
        if (nodep->modName() == m_origTopModuleName) {
            if (v3Global.opt.hierChild() && nodep->modName() == m_modp->origName()) {
                // Only the root of the recursive instantiation can be a hierarchical block.
                nodep->modName(m_modp->name());
            } else if (v3Global.opt.hierChild()) {
                // A bind in another module may still need the path through this instance.
                m_upperCells.insert(nodep);
                return;
            } else {
                VL_DO_DANGLING(pushDeletep(nodep->unlinkFrBack()), nodep);
                return;
            }
        }
        nodep->user1p(m_modp);
        // Only set, as recursive module clones are revisited outside the bind
        if (m_fromBind) nodep->fromBind(true);
        //
        if (!nodep->modp() || cloned) {
            UINFO(4, "Link Cell: " << nodep);
            // Use findIdFallback instead of findIdFlat; it doesn't matter for now
            // but we might support modules-under-modules someday.
            AstNodeModule* cellmodp = resolveModule(nodep, nodep->modName(), m_modp->libname());
            if (cellmodp) {
                if (cellmodp == m_modp || cellmodp->user2p() == m_modp) {
                    UINFO(1, "Self-recursive module " << cellmodp);
                    cellmodp->recursive(true);
                    nodep->recursive(true);
                    if (!cellmodp->recursiveClone()) {
                        // In the non-Vrcm, which needs to point to Vrcm flavor
                        //
                        // Make a clone which this cell points to
                        // Later, the clone's cells will also point clone'd name
                        // This lets us link the XREFs between the (uncloned) children so
                        // they don't point to the same module which would
                        // break parameter resolution.
                        AstNodeModule* otherModp = VN_CAST(cellmodp->user2p(), NodeModule);
                        if (!otherModp) {
                            otherModp = cellmodp->cloneTree(false);
                            otherModp->name(otherModp->name() + "__Vrcm");
                            otherModp->user1p(nullptr);  // Need new vertex
                            otherModp->user2p(cellmodp);
                            otherModp->recursiveClone(true);
                            // user1 etc will retain its pre-clone value
                            cellmodp->user2p(otherModp);
                            v3Global.rootp()->addModulesp(otherModp);
                            newEdge(vertex(cellmodp), vertex(otherModp), 1, false);
                        }
                        cellmodp = otherModp;
                        nodep->modp(cellmodp);
                    } else {
                        // In the Vrcm, which needs to point back to Vrcm flavor
                        // The cell already has the correct resolution (to Vrcm)
                        nodep->modp(cellmodp);
                        // We don't create a V3GraphEdge (as it would be circular)
                    }
                } else {  // Non-recursive
                    // Track module depths, so can sort list from parent down to children
                    nodep->modp(cellmodp);
                    cellEdge(vertex(m_modp), vertex(cellmodp), 1, false, nodep);
                }
            }
        }
        // Remove AstCell(AstPin("",nullptr)), it's a side effect of how we parse "()"
        // the empty middle is identical to the empty rule that must find pins in "(,)".
        if (nodep->pinsp() && !nodep->pinsp()->nextp() && nodep->pinsp()->name() == ""
            && !nodep->pinsp()->exprp()) {
            pushDeletep(nodep->pinsp()->unlinkFrBackWithNext());
        }
        if (nodep->paramsp() && !nodep->paramsp()->nextp() && nodep->paramsp()->name() == ""
            && !nodep->paramsp()->exprp()) {
            pushDeletep(nodep->paramsp()->unlinkFrBackWithNext());
        }
        // Convert .* to list of pins
        FileLine* pinStarFlp = nullptr;
        bool pinDotName = false;
        for (AstPin* const pinp : nodep->pinspList()) {
            if (pinp->svDotName()) pinDotName = true;
            if (pinp->dotStar()) {
                if (pinStarFlp)
                    pinp->v3error("Duplicate .* in an instance (IEEE 1800-2023 23.3.2)");
                pinStarFlp = pinp->fileline();
                // Done with this fake pin
                VL_DO_DANGLING(pinp->unlinkFrBack()->deleteTree(), pinp);
            }
        }
        // Convert unnamed pins to pin number based assignments
        for (AstPin* const pinp : nodep->pinspList()) {
            if (pinp->name() == "") pinp->name("__pinNumber" + cvtToStr(pinp->pinNum()));
        }
        assignParamNumbers(nodep->paramsp());
        if (nodep->modp()) {
            nodep->modName(nodep->modp()->name());
            // Note what pins exist
            std::unordered_set<string> ports;  // Symbol table of all connected port names
            for (AstPin* const pinp : nodep->pinspList()) {
                if ((pinStarFlp || pinDotName) && pinp->name().substr(0, 11) == "__pinNumber") {
                    pinp->v3error("Mixing positional and .*/named instantiation connection"
                                  " (IEEE 1800-2023 23.3.2)");
                }
                if (!pinp->exprp()) {
                    if (pinp->name().substr(0, 11) == "__pinNumber") {
                        pinp->v3warn(PINNOCONNECT,
                                     "Instance pin is not connected: " << pinp->prettyNameQ());
                    } else {
                        pinp->v3warn(PINCONNECTEMPTY,
                                     "Instance pin connected by name with empty reference: "
                                         << pinp->prettyNameQ());
                    }
                }
                ports.insert(pinp->name());
            }
            // We search ports, rather than in/out declarations as they aren't resolved yet,
            // and it's easier to do it now than in V3LinkDot when we'd need to repeat steps.
            for (AstNode* const portnodep : nodep->modp()->stmtspList()) {
                if (const AstPort* const portp = VN_CAST(portnodep, Port)) {

                    if (ports.find(portp->name()) == ports.end()
                        && ports.find("__pinNumber" + cvtToStr(portp->pinNum())) == ports.end()) {
                        if (pinStarFlp) {
                            UINFO(9, "    need .* PORT  " << portp);
                            // Create any not already connected
                            AstPin* const newp = new AstPin{
                                pinStarFlp, 0, portp->name(),
                                new AstParseRef{pinStarFlp, portp->name(), nullptr, nullptr}};
                            newp->svDotName(true);
                            newp->svImplicit(true);
                            nodep->addPinsp(newp);
                        } else {  // warn on the CELL that needs it, not the port

                            // We *might* not want to warn on this port, if it happened to be
                            // an input with a default value in the module declaration. Our
                            // AstPort* (portp) doesn't have that information, but the Module
                            // (nodep->modp()) statements do that have information in an AstVar*
                            // with the same name() as the port. We'll look for that in-line here,
                            // if a port is missing on this instance.

                            // Get the AstVar for this AstPort, if it exists, using this
                            // inefficient O(n) lookup to match the port name.
                            const AstVar* portp_varp = nullptr;
                            for (AstNode* const module_stmtsp : nodep->modp()->stmtspList()) {
                                if (const AstVar* const varp = VN_CAST(module_stmtsp, Var)) {
                                    if (!varp->isParam() && varp->name() == portp->name()) {
                                        // not a parameter, same name, break, this is our varp
                                        // (AstVar*)
                                        portp_varp = varp;
                                        break;
                                    }
                                }
                            }

                            // Is the matching Module port: an INPUT, with default value (in
                            // valuep):
                            if (portp_varp && portp_varp->isInput() && portp_varp->valuep()) {
                                // Do not warn
                                // Create b/c not already connected, and it does exist.
                                AstPin* const newp
                                    = new AstPin{nodep->fileline(), 0, portp->name(), nullptr};
                                nodep->addPinsp(newp);
                            } else {
                                nodep->v3warn(PINMISSING,
                                              "Instance has missing pin: "
                                                  << portp->prettyNameQ() << '\n'
                                                  << nodep->warnContextPrimary() << '\n'
                                                  << portp->warnOther()
                                                  << "... Location of port declaration\n"
                                                  << portp->warnContextSecondary());
                                AstPin* const newp
                                    = new AstPin{nodep->fileline(), 0, portp->name(), nullptr};
                                nodep->addPinsp(newp);
                            }
                        }
                    }
                }
            }
        }
        if (VN_IS(nodep->modp(), Iface)) {
            // Cell really is the parent's instantiation of an interface, not a normal module
            // Make sure we have a variable to refer to this cell, so can <ifacename>.<innermember>
            // in the same way that a child does.  Rename though to avoid conflict with cell.
            // This is quite similar to how classes work; when unpacked
            // classes are better supported may remap interfaces to be more
            // like a class.
            if (!nodep->hasIfaceVar()) {
                const string varName
                    = nodep->name() + "__Viftop";  // V3LinkDot looks for this naming
                AstIfaceRefDType* const idtypep = new AstIfaceRefDType{
                    nodep->fileline(), nodep->name(), nodep->modp()->name()};
                idtypep->ifacep(nullptr);  // cellp overrides
                idtypep->cellp(nodep);  // Only set when real parent cell known.
                AstVar* varp;
                if (nodep->rangep()) {
                    // Multi-dim arrays wrap one UnpackArrayDType per range, innermost first.
                    std::vector<AstRange*> rangesp;
                    for (AstRange* const rp : nodep->rangepList()) rangesp.push_back(rp);
                    AstNodeDType* dtp = idtypep;
                    for (auto it = rangesp.rbegin(); it != rangesp.rend(); ++it) {
                        dtp = new AstUnpackArrayDType{nodep->fileline(), VFlagChildDType{}, dtp,
                                                      (*it)->cloneTree(false)};
                    }
                    varp = new AstVar{nodep->fileline(), VVarType::IFACEREF, varName,
                                      VFlagChildDType{}, dtp};
                } else {
                    varp = new AstVar{nodep->fileline(), VVarType::IFACEREF, varName,
                                      VFlagChildDType{}, idtypep};
                }
                varp->isIfaceParent(true);
                nodep->addNextHere(varp);
                nodep->hasIfaceVar(true);
            }
        }
        if (nodep->modp()) {  //
            iterateChildren(nodep);
        }
        UINFO(4, " Link Cell done: " << nodep);
    }

    void visit(AstRefDType* nodep) override {
        iterateChildren(nodep);
        assignParamNumbers(nodep->paramsp());
        if (m_varp) {  // Parser didn't know what was interface, resolve now
            AstNodeModule* const varModp = findModuleSym(nodep->name(), m_modp->libname());
            if (AstIface* const ifacep = VN_CAST(varModp, Iface)) {
                // Might be an interface, but might also not really be due to interface being
                // hidden by another declaration.  Assume it is relevant and order as-if.
                // This is safe because an interface cannot instantiate a module, so false
                // module->interface edges are harmless.
                newEdge(vertex(m_modp), vertex(ifacep), 1, false);
            }
        }
    }
    void visit(AstClassOrPackageRef* nodep) override {
        iterateChildren(nodep);
        assignParamNumbers(nodep->paramsp());
        // Inside a class, an extends or reference to another class
        // Note we don't add a V3GraphEdge{vertex(m_modp), vertex(nodep->classOrPackagep()}
        // We could for an extends, but for another reference we cannot, as
        // it is legal to have classes both with parameters that link to each other
    }

    void visit(AstVar* nodep) override {
        {
            VL_RESTORER(m_varp);
            m_varp = nodep;
            iterateAndNextNull(nodep->childDTypep());
        }
        iterateAndNextNull(nodep->delayp());
        iterateAndNextNull(nodep->valuep());
        iterateAndNextNull(nodep->attrsp());
    }

    void visit(AstNode* nodep) override { iterateChildren(nodep); }

    // METHODS
    static void warnModDup(AstNodeModule* nodep, const AstNodeModule* firstp) {
        // Report nodep as a duplicate of firstp; caller deletes nodep
        if (firstp->fileline()->warnIsOff(V3ErrorCode::MODDUP)
            || nodep->fileline()->warnIsOff(V3ErrorCode::MODDUP)) {
            return;
        }
        nodep->v3warn(MODDUP, "Duplicate declaration of "
                                  << nodep->verilogKwd() << ": " << nodep->prettyNameQ() << '\n'
                                  << nodep->warnContextPrimary() << '\n'
                                  << firstp->warnOther()
                                  << "... Location of original declaration\n"
                                  << firstp->warnContextSecondary());
    }
    static void renamePackageFromModule(AstPackage* pkgp) {
        // A module and a package may share a name (IEEE 1800-2023 3.13), but their
        // generated C++ classes may not. ...__Vpkg is stripped by prettyName.
        if (pkgp->name() != pkgp->origName()) return;  // Already renamed
        pkgp->name(pkgp->origName() + "__Vpkg");
        UINFO(9, "Package rename as module has same name " << pkgp);
    }
    void readModNames(AstNodeModule* firstp) {
        // mangled_name, BlockOptions
        const V3HierBlockOptSet& hierBlocks = v3Global.opt.hierBlocks();
        const auto hierIt = vlstd::as_const(hierBlocks).find(v3Global.opt.topModule());
        UASSERT((hierIt != hierBlocks.end()) == !!v3Global.opt.hierChild(),
                "information of the top module must exist if --hierarchical-child is set");
        // Look at the new modules, and store pointers to their names
        for (AstNodeModule* const nodep : VNList<AstNodeModule>{firstp}) {
            ++m_statModsScanned;
            if (AstPackage* const pkgp = VN_CAST(nodep, Package)) {
                // Packages have their own global name space (IEEE 1800-2023 3.13)
                const auto result = m_packages.emplace(pkgp->origName(), pkgp);
                if (result.second) {
                    V3Control::applyModule(pkgp);
                    if (findModuleGlobalSym(pkgp->origName())) renamePackageFromModule(pkgp);
                } else if (result.first->second != pkgp) {
                    warnModDup(pkgp, result.first->second);
                    pkgp->unlinkFrBack();
                    VL_DO_DANGLING(pushDeletep(pkgp), pkgp);
                }
                continue;
            }
            if (v3Global.opt.hierChild() && nodep->origName() == hierIt->second.origName()) {
                nodep->name(hierIt->first);  // Change name of this module to be mangled name
                                             // considering parameter
            }
            const AstNodeModule* const libFoundp
                = findModuleLibSym(nodep->origName(), nodep->libname());
            const AstNodeModule* const globalFoundp = findModuleGlobalSym(nodep->name());
            if (libFoundp && libFoundp == nodep) {
                // Ok
            } else if (libFoundp && !globalFoundp) {
                // Clones are locally made and don't need to user-resolve globally
                UASSERT_OBJ(nodep->recursiveClone(), nodep,
                            "Module should be found globally if inserted in lib");
            } else if (libFoundp) {
                if (hierBlocks.find(nodep->name()) == hierBlocks.end()) {
                    warnModDup(nodep, libFoundp);
                }
                nodep->unlinkFrBack();
                VL_DO_DANGLING(pushDeletep(nodep), nodep);
            } else if (globalFoundp && globalFoundp != nodep) {
                // ...__LIB__ stripped by prettyName
                const string newName = nodep->libname() + "__LIB__" + nodep->origName();
                UINFO(9, "Module rename as in multiple libraries " << newName << " <- " << nodep);
                insertModInLib(nodep->origName(), nodep->libname(), nodep);  // Original name
                nodep->name(newName);
                insertModInGlobalLib(nodep->name(), nodep);
                V3Control::applyModule(nodep);
            } else {
                insertModInLib(nodep->origName(), nodep->libname(), nodep);
                insertModInGlobalLib(nodep->name(), nodep);
                V3Control::applyModule(nodep);
                // Resolve package/module name collisions, whichever was declared first
                const auto pkgIt = m_packages.find(nodep->name());
                if (pkgIt != m_packages.end()) renamePackageFromModule(pkgIt->second);
            }
        }
        // if (debug() >= 9) m_mods.dump(cout, "-syms: ");
    }

public:
    // CONSTRUCTORS
    LinkCellsVisitor(AstNetlist* nodep, VInFilter* filterp, LinkCellsState& state)
        : m_filterp{filterp}
        , m_state{state}
        , m_mods{nodep} {
        if (v3Global.opt.hierChild()) {
            const V3HierBlockOptSet& hierBlocks = v3Global.opt.hierBlocks();
            UASSERT(!v3Global.opt.topModule().empty(),
                    "top module must be explicitly specified in hierarchical mode");
            const V3HierBlockOptSet::const_iterator hierIt
                = hierBlocks.find(v3Global.opt.topModule());
            UASSERT(hierIt != hierBlocks.end(),
                    "top module must be listed in --hierarchical-block");
            m_origTopModuleName = hierIt->second.origName();
        } else {
            m_origTopModuleName = v3Global.opt.topModule();
        }
        removeLibFlag();
        iterate(nodep);
    }
    ~LinkCellsVisitor() override {
        V3Stats::addStat("LinkCells, Modules scanned", m_statModsScanned);
        if (debug() >= 5 || dumpGraphLevel() >= 5) { m_mods.dumpFilePrefixed("linkcells"); }
    }
};

//######################################################################
// Link class functions

// A non-ANSI port expression names one internal port or concatenates port references.
// Only the bases are driven. The indices are constant expressions in the module's scope.
static bool collectInputPortRefs(AstNodeExpr* exprp, std::vector<AstParseRef*>& refs) {
    if (AstConcat* const concatp = VN_CAST(exprp, Concat)) {
        return collectInputPortRefs(concatp->lhsp(), refs)
               && collectInputPortRefs(concatp->rhsp(), refs);
    }
    while (AstNodePreSel* const selp = VN_CAST(exprp, NodePreSel)) {
        selp->constantSelect(true);
        exprp = selp->fromp();
    }
    if (AstParseRef* const refp = VN_CAST(exprp, ParseRef)) {
        refs.push_back(refp);
        return true;
    }
    return false;
}

static void lowerNamedInputPorts(AstNetlist* rootp) {
    for (AstNodeModule* const modp : rootp->modulespList()) {
        std::vector<AstPort*> ports;
        for (AstNode* const itemp : modp->stmtspList()) {
            if (AstPort* const portp = VN_CAST(itemp, Port)) {
                if (portp->exprp()) ports.push_back(portp);
            }
        }
        if (ports.empty()) continue;
        // Collect declarations before lowering: several ports can select bits of one input.
        std::unordered_map<string, AstVar*> inputs;
        std::unordered_set<string> implicitPorts;
        for (AstNode* const itemp : modp->stmtspList()) {
            if (AstVar* const varp = VN_CAST(itemp, Var)) {
                if (varp->isInput()) inputs.emplace(varp->name(), varp);
            } else if (const AstPort* const portp = VN_CAST(itemp, Port)) {
                if (!portp->exprp()) implicitPorts.insert(portp->name());
            }
        }
        for (AstPort* const portp : ports) {
            FileLine* const flp = portp->fileline();
            AstNodeExpr* targetp = portp->exprp();
            // The parser represents braces as a one-fold replication around the concatenation.
            if (AstReplicate* const replp = VN_CAST(targetp, Replicate)) {
                if (const AstConst* const countp = VN_CAST(replp->countp(), Const)) {
                    if (countp->isOne()) targetp = replp->srcp();
                }
            }
            std::vector<AstParseRef*> targets;
            bool valid = collectInputPortRefs(targetp, targets);
            for (const AstParseRef* const refp : targets) {
                if (!inputs.count(refp->name()) || implicitPorts.count(refp->name()))
                    valid = false;
            }
            if (!valid) {
                if (!v3Global.opt.bboxUnsup()) {
                    portp->v3warn(E_UNSUPPORTED,
                                  "Unsupported: complex ports (IEEE 1800-2023 23.2.2.1/2)");
                }
                portp->exprp()->unlinkFrBack()->deleteTree();
                continue;
            }
            // An explicit port's name is external; its expression resolves in module scope
            // (IEEE 1800-2023 23.2.2.1). LinkDot binds named pins to this private formal.
            const string formalName = AstPort::exprName(portp->name());
            for (AstParseRef* const refp : targets) {
                AstVar* const varp = inputs.at(refp->name());
                // Non-ANSI header references precede their declarations in the module body.
                AstVarRef* const writep = new AstVarRef{refp->fileline(), varp, VAccess::WRITE};
                if (targetp == refp) targetp = writep;
                refp->replaceWith(writep);
                refp->deleteTree();
                varp->direction(VDirection::NONE);
                varp->declDirection(VDirection::NONE);
                if (varp->varType() == VVarType::PORT) varp->varType(VVarType::WIRE);
            }
            // The selected element can itself be packed or depend on a parameter.
            AstNodeExpr* const typeExprp = portp->exprp()->cloneTree(false);
            typeExprp->foreach([](AstVarRef* refp) { refp->access(VAccess::READ); });
            AstRefDType* const dtypep
                = new AstRefDType{flp, AstRefDType::FlagTypeOfExpr{}, typeExprp};
            AstVar* const formalp
                = new AstVar{flp, VVarType::WIRE, formalName, VFlagChildDType{}, dtypep};
            formalp->origName(portp->name());
            formalp->direction(VDirection::INPUT);
            formalp->declDirection(VDirection::INPUT);
            targetp->unlinkFrBack();
            modp->addStmtsp(formalp);
            AstVarRef* const readp = new AstVarRef{flp, formalp, VAccess::READ};
            modp->addStmtsp(new AstAlways{new AstAssignW{flp, targetp, readp}});
            portp->replaceWith(new AstPort{flp, portp->pinNum(), formalName});
            portp->deleteTree();
        }
    }
}

void V3LinkCells::link(AstNetlist* nodep, VInFilter* filterp) {
    UINFO(4, __FUNCTION__ << ": ");
    // Configs must be parsed first because they determine the library search order for linking
    LinkCellsState state;
    { LinkConfigsVisitor{nodep, state}; }
    { LinkCellsVisitor{nodep, filterp, state}; }
    lowerNamedInputPorts(nodep);
}
