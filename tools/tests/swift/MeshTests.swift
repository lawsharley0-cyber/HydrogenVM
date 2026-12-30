import Foundation
@main struct MeshTests {
    static func main() {
        let v = "v 0 0 0\nv 2 0 0\nv 2 2 0\nv 0 2 0\n"
        func read(_ face: String) -> MuseumMesh? { MuseumMesh(Data((v + face).utf8)) }
        precondition(read("f 1/1 2/2 3/3 4/4")?.faces.count == 2)
        precondition(read("f -3 -2 -1")?.vertices[0].x == -0.5)
        for bad in ["f 0 1 2", "f 1 2 5", "f -5 -4 -3", "f 1 2", "v nan 1 0\nf 1 2 3", "mtllib invalid"] {
            precondition(read(bad) == nil)
        }
        print("Mesh viewer checks passed")
    }
}
