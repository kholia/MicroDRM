#include <cassert>
#include <cstdio>

#include "util/Vector.h"

int main()
{
    CMatrix<int> matrix(3, 5, 7);
    assert(matrix.NumRows() == 3);
    assert(matrix.NumColumns() == 5);
    assert(&matrix[1][0] == &matrix[0][0] + 5);
    assert(&matrix[2][0] == &matrix[0][0] + 10);

    int* const originalStorage = &matrix[0][0];
    matrix.Init(3, 5);
    assert(&matrix[0][0] == originalStorage);
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 5; ++column)
            matrix[row][column] = row * 100 + column;

    CVector<int> copiedRow(matrix[1]);
    for (int column = 0; column < 5; ++column)
        assert(copiedRow[column] == 100 + column);
    CVector<int> assignedRow(5);
    assignedRow = matrix[1];
    for (int column = 0; column < 5; ++column)
        assert(assignedRow[column] == 100 + column);

    CVector<int> replacement(5);
    for (int column = 0; column < 5; ++column)
        replacement[column] = 900 + column;
    matrix[2] = replacement;
    for (int column = 0; column < 5; ++column)
        assert(matrix[2][column] == 900 + column);

    CMatrix<int> copy(matrix);
    CMatrix<int> assigned;
    assigned = matrix;
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 5; ++column)
        {
            assert(copy[row][column] == matrix[row][column]);
            assert(assigned[row][column] == matrix[row][column]);
        }

    matrix.Init(2, 7, -3);
    assert(&matrix[1][0] == &matrix[0][0] + 7);
    for (int row = 0; row < 2; ++row)
        for (int column = 0; column < 7; ++column)
            assert(matrix[row][column] == -3);

    matrix.Init(0, 0);
    assert(matrix.NumRows() == 0);
    assert(matrix.NumColumns() == 0);

    int externalStorage[20] = {};
    CVector<int> externalRows[4];
    {
        CMatrix<int> external;
        external.AttachExternal(externalStorage, externalRows, 4, 5);
        external[3][4] = 1234;
        assert(&external[3][0] == externalStorage + 15);
        assert(externalStorage[19] == 1234);

        /* Rebinding changes only the views; it must neither allocate nor
           attempt to own the caller's fixed storage. */
        external.AttachExternal(externalStorage, externalRows, 2, 10);
        assert(&external[1][0] == externalStorage + 10);
        assert(external[1][9] == 1234);
    }
    assert(externalStorage[19] == 1234);

    std::puts("contiguous matrix test: PASS");
    return 0;
}
