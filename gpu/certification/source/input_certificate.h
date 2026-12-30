#pragma once
#include "solid_geometry.h"
namespace ccx_cert::detail {
struct Parser {
    Deck deck;
    Geometry geom{deck};
    Grid grid;
    Card active=Card::none;
    std::string current_set, material;
    std::vector<Bc> model_bcs;
    std::vector<unsigned char> fixed, first_fixed;
    int step=0, step_boundary_cards=0, free_dofs=0, lines=0;
    bool in_step=false, is_static=false, same_dofs=true, generate=false, model_closed=false;
    bool had_model_boundary=false;
    void apply_bc(const Bc& bc) {
        each_id(bc.target,deck.nsets,[&](int id){
            auto it=deck.node_index.find(id);require(it!=deck.node_index.end(),"unknown_boundary_node");
            fixed[it->second]|=static_cast<unsigned char>(bc.mask);
        });
    }
    void prepare_model() {
        geom.prepare();fixed.resize(deck.nodes.size(),0);
        for(auto& b:model_bcs)apply_bc(b);
        had_model_boundary=!model_bcs.empty();
        model_closed=true;
    }
    void close_step() {
        require(in_step&&is_static,"step_without_static");
        if(step==1) {free_dofs=geom.restrained(fixed);first_fixed=fixed;}
        else if(first_fixed!=fixed) {geom.restrained(fixed);same_dofs=false;}
        in_step=false;
    }
    void output_options(const std::string& key,const Options& o) {
        o.allow({"NSET","ELSET","FREQUENCY","TOTALS","OUTPUT","GLOBAL","LASTITERATIONS",
            "CONTACTELEMENTS","TIMEPOINTS","TIMEPOINT","POSITION","FREQUENCYF","OUTPUTALL"});
        // Only ordinary nodal / solid output. Time point groups, contact and element recovery
        // with additional constraints are delegated to the inherited execution path.
        require(!o.has("CONTACTELEMENTS")&&!o.has("TIMEPOINTS")&&!o.has("TIMEPOINT")&&!o.has("LASTITERATIONS")
            &&!o.has("FREQUENCYF")&&!o.has("OUTPUTALL"),"special_output_request");
        if(o.has("NSET"))require(deck.nsets.count(name(o.get("NSET")))!=0,"unknown_output_nset");
        if(o.has("ELSET"))require(deck.esets.count(name(o.get("ELSET")))!=0,"unknown_output_elset");
        if(o.has("TOTALS"))require(o.get("TOTALS")=="YES"||o.get("TOTALS")=="NO"||o.get("TOTALS")=="ONLY","invalid_totals");
        if(o.has("GLOBAL"))require(o.get("GLOBAL")=="YES"||o.get("GLOBAL")=="NO","invalid_output_frame");
        if(o.has("OUTPUT"))require(o.get("OUTPUT")=="3D"||o.get("OUTPUT")=="2D","invalid_output_mode");
        if(o.has("POSITION"))require(o.get("POSITION")=="INTEGRATIONPOINTS"||o.get("POSITION")=="AVERAGEDATNODES","invalid_output_position");
        if(o.has("FREQUENCY"))require(o.get("FREQUENCY")=="0"||integer(o.get("FREQUENCY"))>0,"invalid_frequency");
        require(in_step&&is_static&&!key.empty(),"output_outside_static_step");
        active=Card::output;
    }
    void finish_card() const {
        if(active==Card::elastic||active==Card::density)require(lines==1,"elastic_or_density_row_count");
        if(active==Card::node||active==Card::element||active==Card::nset||active==Card::elset)
            require(lines>0,"empty_model_card");
    }
    void keyword(const Fields& f) {
        finish_card();
        active=Card::none;lines=0;generate=false;
        const std::string k=upper(f[0]);
        Options o(f);
        if(k=="*STEP") {
            o.allow({"NLGEOM","INC","NAME"});
            require(!in_step&&(!o.has("NLGEOM")||o.get("NLGEOM")=="NO"),"nonlinear_or_nested_step");
            if(o.has("INC"))integer(o.get("INC"));
            if(o.has("NAME"))name(o.get("NAME"));
            if(!model_closed)prepare_model();
            in_step=true;is_static=false;step_boundary_cards=0;++step;
            return;
        }
        if(k=="*ENDSTEP"){o.allow({});close_step();return;}
        if(k=="*STATIC") {
            o.allow({"SOLVER","DIRECT"});
            require(in_step&&!is_static&&o.get("SOLVER")=="PARDISO"&&(!o.has("DIRECT")||o.get("DIRECT").empty()),"requires_linear_static_pardiso");
            is_static=true;active=Card::time;return;
        }
        if(k=="*BOUNDARY") {
            o.allow({"OP"});
            require((!model_closed||(in_step&&is_static))&&(!o.has("OP")||o.get("OP")=="MOD"||o.get("OP")=="NEW"),"unsupported_boundary");
            if(o.get("OP")=="NEW") {
                // CalculiX implements OP only on the first boundary card in a step.
                // Model-level SPC lifetime under OP=NEW is left to CalculiX.
                require(in_step&&step_boundary_cards==0&&!had_model_boundary,"ambiguous_boundary_reset");
                std::fill(fixed.begin(),fixed.end(),static_cast<unsigned char>(0));
            }
            ++step_boundary_cards;active=Card::bc;return;
        }
        if(k=="*CLOAD"||k=="*DLOAD") {
            o.allow({"OP"});
            require(in_step&&is_static&&(!o.has("OP")||o.get("OP")=="MOD"||o.get("OP")=="NEW"),"unsupported_load");
            active=k=="*CLOAD"?Card::cload:Card::dload;return;
        }
        if(k=="*NODEFILE"||k=="*ELFILE"||k=="*NODEPRINT"||k=="*ELPRINT"||k=="*NODEOUTPUT"||k=="*ELEMENTOUTPUT") {
            output_options(k,o);return;
        }
        require(!model_closed,"unsupported_step_card");
        if(k=="*HEADING"){o.allow({});active=Card::heading;return;}
        if(k=="*NODE") {
            o.allow({"NSET"});current_set=o.has("NSET")?name(o.get("NSET")):"";active=Card::node;return;
        }
        if(k=="*ELEMENT") {
            o.allow({"TYPE","ELSET"});
            auto t=o.get("TYPE");
            int kind=t=="C3D4"?4:t=="C3D6"?6:t=="C3D8"?8:t=="C3D10"?10:0;
            require(kind!=0,"unsupported_element");
            require(deck.kind==0||kind==deck.kind,"mixed_element_families");deck.kind=kind;
            current_set=o.has("ELSET")?name(o.get("ELSET")):"";active=Card::element;return;
        }
        if(k=="*NSET"||k=="*ELSET") {
            bool n=k=="*NSET";const char* which=n?"NSET":"ELSET";
            o.allow({which,"GENERATE"});current_set=name(o.get(which));
            generate=o.has("GENERATE");require(!generate||o.get("GENERATE").empty(),"invalid_generate_option");
            active=n?Card::nset:Card::elset;return;
        }
        if(k=="*MATERIAL") {
            o.allow({"NAME"});material=name(o.get("NAME"));
            require(deck.materials.emplace(material,P3{}).second,"duplicate_material");return;
        }
        if(k=="*ELASTIC") {
            o.allow({"TYPE"});require(!material.empty()&&(!o.has("TYPE")||o.get("TYPE")=="ISO"),"unsupported_elasticity");
            require(deck.materials.at(material)[2]==0,"multiple_elastic_definitions");
            active=Card::elastic;return;
        }
        if(k=="*DENSITY"){o.allow({});require(!material.empty(),"density_without_material");active=Card::density;return;}
        if(k=="*SOLIDSECTION") {
            o.allow({"ELSET","MATERIAL"});
            deck.sections.emplace_back(name(o.get("ELSET")),name(o.get("MATERIAL")));return;
        }
        require(false,"unsupported_model_card");
    }
    void data(const Fields& f) {
        ++lines;
        switch(active) {
        case Card::node: {
            require(f.n==4,"node_coordinate_count");
            Node n{integer(f[0]),{real(f[1]),real(f[2]),real(f[3])}};
            deck.nodes.push_back(n);if(!current_set.empty())deck.nsets[current_set].push_back(n.id);
            break;
        }
        case Card::element: {
            require(f.n==deck.kind+1,"element_connectivity_count");
            Element e{};e.id=integer(f[0]);
            for(int i=0;i<deck.kind;++i)e.v[i]=integer(f[i+1]);
            deck.elements.push_back(e);
            if(!current_set.empty())deck.esets[current_set].push_back(e.id);
            break;
        }
        case Card::nset: case Card::elset: {
            bool node=active==Card::nset;
            add_set(deck,node?deck.nsets:deck.esets,current_set,f,generate,node);break;
        }
        case Card::elastic: {
            require(f.n==2&&lines==1,"temperature_dependent_or_invalid_elasticity");
            double e=real(f[0]),nu=real(f[1]);
            require(e>1e-90&&e<1e90&&nu>-1.+1e-8&&nu<.5-1e-8,"nonpositive_or_extreme_elasticity");
            deck.materials.at(material)={e,nu,1};break;
        }
        case Card::density: {
            require(f.n==1&&lines==1,"nonconstant_or_invalid_density");
            double rho=real(f[0]);
            require(rho>0&&deck.densities.emplace(material,rho).second,"nonpositive_or_duplicate_density");
            break;
        }
        case Card::bc: {
            require(f.n>=2&&f.n<=4,"boundary_field_count");
            int first=integer(f[1]);int last=f.n>=3&&!f[2].empty()?integer(f[2]):first;
            require(first<=last&&last<=3,"nontranslational_boundary");
            if(f.n==4&&!f[3].empty())real(f[3]);
            Bc b{upper(f[0]),(1<<last)-(1<<(first-1))};
            if(in_step)apply_bc(b);else model_bcs.push_back(b);break;
        }
        case Card::cload: {
            require(f.n==3&&integer(f[1])<=3,"nontranslational_load");real(f[2]);
            each_id(upper(f[0]),deck.nsets,[&](int id){require(deck.node_index.count(id)!=0,"unknown_cload_node");});
            break;
        }
        case Card::dload: {
            require(f.n>=2,"invalid_dload");auto face=upper(f[1]);
            if(face=="GRAV") {
                require(f.n==6&&real(f[2])>0,"invalid_gravity");
                P3 dir={real(f[3]),real(f[4]),real(f[5])};
                require(std::abs(dot(dir,dir)-1.)<=1e-8,"gravity_vector_not_unit");
                each_id(upper(f[0]),deck.esets,[&](int id){
                    auto it=geom.element_index.find(id);
                    require(it!=geom.element_index.end()&&geom.has_density[it->second],"gravity_without_positive_density");
                });
                break;
            }
            require(f.n==3,"non_pressure_load");
            int count=deck.kind==8?6:deck.kind==6?5:4;
            require(face.size()==2&&face[0]=='P'&&face[1]>='1'&&face[1]<'1'+count,"nonconstant_face_pressure");
            real(f[2]);each_id(upper(f[0]),deck.esets,[&](int id){require(geom.element_index.count(id)!=0,"unknown_dload_element");});break;
        }
        case Card::time:
            require(lines==1&&f.n<=4,"static_time_record");
            for(int i=0;i<f.n;++i)if(!f[i].empty())require(real(f[i])>0,"nonpositive_time");
            break;
        case Card::output:
            for(int i=0;i<f.n;++i) {
                auto v=upper(f[i]);require(v=="U"||v=="RF"||v=="S"||v=="E"||v=="ME"||v=="ENER"||
                    v=="ELSE"||v=="ELKE"||v=="EVOL"||v=="PE"||v=="PEEQ"||v=="ZZS"||v=="ERR",
                    "unsupported_output_variable");
            }
            break;
        default: require(false,"unexpected_data_record");
        }
    }
    void scan(std::string_view src) {
        while(!src.empty()) {
            size_t eol=src.find('\n');
            auto line=trim(src.substr(0,eol));
            if(eol==src.npos)src={};else src.remove_prefix(eol+1);
            if(line.empty())continue;
            // NUL/legacy DOS EOF, embedded CR, or non-ASCII keyword/data records may
            // be interpreted differently by the legacy C/Fortran input reader.
            require(line.find_first_of(std::string_view("\0\x1a\r",3))==line.npos,"ambiguous_control_byte");
            if(line.substr(0,2)=="**")continue;
            if(line.front()!='*'&&active==Card::heading){++lines;continue;}
            require(line.size()<1320,"overlong_record");
            for(unsigned char c:line)require(c=='\t'||(c>=32&&c<127),"non_ascii_card_or_data");
            if(line.front()=='*')keyword(Fields(line));
            else data(Fields(line));
        }
        finish_card();
        require(step>0&&!in_step,"incomplete_step");
        deck.steps=step;
        if(same_dofs)geom.grid_for(first_fixed,grid);
    }
};
}
