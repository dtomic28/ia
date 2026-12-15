#include <iostream>
#include <string>

#include "simplex.h"

// Usage: vaja3_cli [file], the default file is lprogram.txt
int main(int argc, char* argv[]) {
    const std::string path = argc > 1 ? argv[1] : "lprogram.txt";

    LinearProgram<double> lp;
    try {
        lp = readLinearProgram<double>(path);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

    printLinearProgram(lp);

    Simplex<double> solver(lp);
    const SimplexResult<double> result = solver.solve();

    switch (result.status) {
        case SimplexStatus::infeasible:
            std::cout << "No solution: the initial solution is infeasible (negative value in vector b).\n";
            return 2;
        case SimplexStatus::unbounded:
            std::cout << "No solution: the linear program is unbounded.\n";
            return 3;
        case SimplexStatus::optimal:
            break;
    }

    for (int i = 0; i < lp.size(); i++)
        std::cout << 'x' << (i + 1) << ": " << result.x[i] << '\n';
    std::cout << "\nz: " << result.z << '\n';
    return 0;
}
