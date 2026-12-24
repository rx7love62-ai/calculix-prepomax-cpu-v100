// Classify on the existing sequential read. No mesh storage or numeric changes.
// This is a dispatch filter only. The original solver validates the input, and
// its guard must still verify all solves before any result can be published.
struct NativeInput {
    enum class Rows { other, nodes, elements, elastic, density, output, faces, pressures } rows = Rows::other;
    uint64_t nodes = 0, elements = 0;
    unsigned materials = 0, elastic_cards = 0, elastic_records = 0;
    bool supported = true, ascii = false, binary = false, nonlinear = false;
    bool section = false, boundary = false, interaction = false, contact = false, surface = false;
    int current_width=0;
    bool widths_ok=true, spring=false, material_switch=false, thermal_load=false, pending=false;
    bool plain_records = true, wall_elastic=true;
    // Dispatch heuristic only. Conservative on near-incompressibility or
    // extreme material contrast. Never mutate or round the input deck.
    double wall_lo=0, wall_hi=0;

    // PrePoMax can describe a loaded face both as an element surface
    // and as a DLOAD on the same set. Keep the surface flag for all
    // material, contact, thread and solver policies.
    bool pressure_only = true, empty_surface = false;
    std::map<std::pair<std::string, char>, bool> pressure_faces;
    bool loaded_faces_only() const {
        return pressure_only && !empty_surface && !nonlinear && !spring &&
            !thermal_load && !material_switch && !pressure_faces.empty() &&
            std::all_of(pressure_faces.begin(), pressure_faces.end(),
                        [](const auto& face) { return face.second; });
    }

    void record(std::string_view line, int width) {
        if (rows == Rows::faces || rows == Rows::pressures) {
            const auto values = fields(line);
            const bool face = rows == Rows::faces;
            const auto side = values.size() > 1 ? token(values[1]) : "";
            double magnitude = 0.0;
            if (values.size() != (face ? 2u : 3u) || values[0].empty() ||
                side.size() != 2 || side[0] != (face ? 'S' : 'P') ||
                side[1] < '1' || side[1] > '6' ||
                (!face && !try_number(values[2], magnitude))) {
                pressure_only = false;
            } else if (face) {
                empty_surface = false;
                pressure_faces[{token(values[0]), side[1]}] = false;
            } else {
                const auto it = pressure_faces.find({token(values[0]), side[1]});
                if (it != pressure_faces.end()) it->second = true;
            }
            return;
        }
        if (rows == Rows::nodes || rows == Rows::elements) {
            const bool node = rows == Rows::nodes;
            // CalculiX C3D20 can continue after the first fifteen nodes.
            if(pending){
                pending=false;
                if(node || width!=20 || line.size()>=1320 || line.back()==',' ||
                   std::count(line.begin(),line.end(),',')!=4)plain_records=false;
                return;
            }
            if (node) ++nodes; else ++elements;
            if(!node && width==20 && line.size()<1320 && line.back()==',' &&
               std::count(line.begin(),line.end(),',')==16){pending=true;return;}
            if (line.size() >= 1320 || line.back() == ',' ||
                std::count(line.begin(), line.end(), ',') != (node ? 3 : width))
                plain_records = false;
        } else if (rows == Rows::elastic) {
            ++elastic_records;
            const auto pair=fields(line);
            if(pair.size()==2) {
                auto number=[](std::string_view raw,double& out) {
                    std::string s=token(raw);
                    std::replace(s.begin(),s.end(),'D','E');
                    char *end=nullptr;
                    out=std::strtod(s.c_str(),&end);
                    return !s.empty() && end==s.c_str()+s.size() && std::isfinite(out);
                };
                double emod=0,nu=0;
                if(!number(pair[0],emod) || !number(pair[1],nu) || emod<=0 || nu>=0.49 || nu<=-0.95)
                    wall_elastic=false;
                else {
                    wall_lo=wall_lo==0?emod:std::min(wall_lo,emod);
                    wall_hi=std::max(wall_hi,emod);
                    if(wall_hi/wall_lo>1e4)wall_elastic=false;
                }
            } else wall_elastic=false;
            if (std::count(line.begin(), line.end(), ',') != 1) supported = false;
        } else if (rows == Rows::density && line.find(',') != line.npos) {
            supported = false;
        } else if (rows == Rows::output) {
            for (auto field : fields(line)) {
                const auto key = token(field);
                if (key != "U" && key != "RF" && key != "S" && key != "E" && key != "ME" &&
                    key != "NOE" && key != "PEEQ" && key != "ENER" && key != "ERR") supported = false;
            }
        }
    }
    void keyword(const std::string& card, const std::vector<std::string_view>& data) {
        if(pending){pending=false;plain_records=false;}
        if (empty_surface || card == "*SURFACEINTERACTION" || card == "*FRICTION" ||
            card == "*CONTACTFILE" || card == "*CONTACTPRINT") pressure_only = false;
        rows = Rows::other;
        static const std::array simple = {
            "*HEADING", "*NSET", "*ELSET", "*ENDSTEP", "*DLOAD", "*CLOAD", "*NODEPRINT",
            "*ELPRINT", "*CONTACTFILE", "*CONTACTPRINT", "*FRICTION", "*EXPANSION",
            "*CONDUCTIVITY", "*SPECIFICHEAT", "*SURFACEINTERACTION"
        };
        if(card=="*CHANGESOLIDSECTION") material_switch=true;
        else if(card=="*TEMPERATURE") thermal_load=true;
        else if(card=="*INITIALCONDITIONS" && data.size()==2 && token(data[1])=="TYPE=TEMPERATURE") thermal_load=true;
        else if(card=="*SPRING") spring=true;
        else if (card == "*NODE") rows = Rows::nodes;
        else if (card == "*ELEMENT") rows = Rows::elements;
        else if (card == "*ELASTIC") { ++elastic_cards; rows = Rows::elastic; }
        else if (card == "*DENSITY") rows = Rows::density;
        else if (card == "*MATERIAL") ++materials;
        else if (card == "*SOLIDSECTION") section = true;
        else if (card == "*BOUNDARY") boundary = true;
        else if (card == "*SURFACE") {
            surface = true;
            bool element = false, named = false;
            for (size_t i = 1; i < data.size(); ++i) {
                const auto opt = token(data[i]);
                if (opt == "TYPE=ELEMENT") element = true;
                if (opt.rfind("NAME=", 0) == 0 && opt.size() > 5) named = true;
            }
            pressure_only &= data.size() == 3 && element && named;
            if (pressure_only) { rows = Rows::faces; empty_surface = true; }
        }
        else if (card == "*DLOAD" && surface && pressure_only && !contact)
            rows = Rows::pressures;
        else if (card == "*SURFACEBEHAVIOR") interaction = true;
        else if (card == "*CONTACTPAIR") contact = true;
        else if (card == "*NODEFILE" || card == "*ELFILE") { ascii = true; rows = Rows::output; }
        else if (card == "*NODEOUTPUT" || card == "*ELEMENTOUTPUT" || card == "*CONTACTOUTPUT") binary = true;
        else if (card != "*STEP" && card != "*STATIC" &&
                 std::find(simple.begin(), simple.end(), card) == simple.end()) supported = false;
        bool face_pair = false, linear = false;
        unsigned types = 0;
        for (size_t i = 1; i < data.size(); ++i) {
            const auto opt = token(data[i]);
            if (card == "*ELEMENT" && opt.rfind("TYPE=",0) == 0) ++types;
            if (card == "*STEP") {
                if (opt == "NLGEOM" || opt == "NLGEOM=YES") nonlinear = true;
                else if (opt != "NLGEOM=NO" && opt.rfind("NAME=",0) && opt.rfind("INC=",0)) supported = false;
            }
            if (card == "*STATIC" && opt != "SOLVER=PARDISO" && opt != "DIRECT") supported = false;
            if (card == "*ELASTIC" && opt != "TYPE=ISO") supported = false;
            if (opt == "TYPE=SURFACETOSURFACE") face_pair = true;
            if (opt == "PRESSURE-OVERCLOSURE=LINEAR") linear = true;
        }
        if ((card == "*CONTACTPAIR" && !face_pair) || (card == "*SURFACEBEHAVIOR" && !linear) ||
            (card == "*ELEMENT" && types != 1)) supported = false;
    }

    bool possible_grid() const {
        // A complete Cartesian brick grid must have x*y*z nodes and
        // (x-1)*(y-1)*(z-1) cells. Only reject a mathematically impossible
        // pair. The full proof still checks coordinates, connectivity and BCs.
        if (!plain_records || !nodes || !elements || nodes > UINT32_MAX) return true;
        for (uint64_t x = 2; x <= nodes/x/x; ++x) {
            if (nodes%x || elements%(x-1)) continue;
            const uint64_t yz = nodes/x;
            for (uint64_t y=x; y <= yz/y; ++y)
                if (!(yz%y) && elements/(x-1) == (y-1)*(yz/y-1)) return true;
        }
        return false;
    }
};
