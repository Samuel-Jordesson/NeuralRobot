#pragma once
#include <glm/glm.hpp>

#include <string>
#include <vector>

// Malha editável (como no modo de edição do Blender): vértices e faces poligonais (anti-horário vistas
// de fora). Serve para as formas criadas no editor (cubo, esfera, pirâmide) e para mexer nelas:
// mover/escalar vértices, extrudar faces e chanfrar (bevel) arestas.
struct EditMesh {
    std::vector<glm::vec3> v;
    std::vector<std::vector<int>> f;

    static EditMesh cube();     // 1 m, base em y = 0
    static EditMesh sphere();   // 1 m de diâmetro, base em y = 0
    static EditMesh pyramid();  // base 1 m, altura 1 m

    glm::vec3 faceNormal(int fi) const;
    glm::vec3 faceCenter(int fi) const;
    void bounds(glm::vec3& lo, glm::vec3& hi) const;
    // Triângulos com normal da face (arestas duras) e uv projetada pela face.
    void triangulate(std::vector<glm::vec3>& pos, std::vector<glm::vec3>& nrm, std::vector<glm::vec2>& uv,
                     std::vector<unsigned>& idx, bool smooth = false) const;
    // Arestas únicas (a < b).
    std::vector<std::pair<int, int>> edges() const;

    // Extruda as faces (região): as bordas ganham paredes e as faces saem 'dist' na normal média.
    // Devolve os vértices novos (os que se mexem) para continuar arrastando.
    std::vector<int> extrudeFaces(const std::vector<int>& faces, float dist);
    // Chanfra a aresta (a, b) com 'width' metros em cada face; segments > 1 arredonda.
    bool bevelEdge(int a, int b, float width, int segments = 1);
    // Faces que usam só vértices da lista.
    std::vector<int> facesOfVerts(const std::vector<int>& verts) const;
    void removeUnused();

    std::string serialize() const;            // "nv x y z ... nf k i i i ..."
    bool parse(const std::string& text);
};
