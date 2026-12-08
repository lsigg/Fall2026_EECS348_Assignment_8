/*
 * EECS 348 - Software Engineering I - Assignment 8
 * Program: Assignment8.cpp
 * Description:
 *   Uses a MySQL Facade with one public SQL method, sqlCommand(std::string),
 *   to create the five required tables, load their rows from the supplied CSV
 *   files, and execute the twelve SQL operations carried forward from the
 *   supplied Assignment 7 program.
 * Inputs:
 *   MySQL username/database name and password entered at the console;
 *   course.csv, enrollment.csv, faculty.csv, offering.csv, and student.csv
 *   in the program's current working directory.
 * Outputs:
 *   Confirmation messages and SQL result tables printed to standard output.
 * Collaborators: Update this field with any assigned student collaborator.
 * Other sources:
 *   Assignment 8 instructions, supplied Assignment 7 source/diagrams/CSV files,
 *   and OpenAI ChatGPT assistance. Identify all assistance actually used.
 * Author: REPLACE WITH YOUR FULL NAME
 * Creation date: 2026-12-08
 * Review by: Logan Sigg
 *
 * Review this program, replace the author placeholder, and verify the
 * implementation on the EECS Cycle server before submission.
 */

#include <algorithm>                 // Provides max() for display-width calculations.
#include <cctype>                    // Provides character classification helpers.
#include <cstdlib>                   // Provides standard utility declarations.
#include <fstream>                   // Provides file input for CSV files.
#include <iomanip>                   // Provides formatted console output.
#include <iostream>                  // Provides console input and output.
#include <memory>                    // Provides unique_ptr for owned database objects.
#include <set>                       // Provides sets for numeric-column identification.
#include <sstream>                   // Provides string streams for parsing and SQL building.
#include <stdexcept>                 // Provides runtime_error for input and file failures.
#include <string>                    // Provides the standard string type.
#include <vector>                    // Provides vectors for CSV rows and result tables.
#include <mysql_driver.h>            // Provides the MySQL Connector/C++ driver.
#include <mysql_connection.h>        // Provides the MySQL connection class.
#include <cppconn/statement.h>       // Provides SQL statement execution.
#include <cppconn/resultset.h>       // Provides SQL query result access.
#include <cppconn/resultset_metadata.h> // Provides result-column metadata.
#include <cppconn/exception.h>       // Provides MySQL Connector/C++ exceptions.

using namespace std;                 // Allows standard-library names without std:: prefixes.

// Parses one CSV record while respecting quoted fields and escaped quote characters.
vector<string> parseCsvLine(const string& line) {
    vector<string> fields;           // Stores every field parsed from this CSV record.
    string field;                    // Accumulates the characters in the current field.
    bool quoted = false;             // Tracks whether the parser is inside a quoted field.
    for (size_t i = 0; i < line.size(); ++i) { // Examines each character in the input record.
        char ch = line[i];           // Reads the current character once.
        if (ch == '"') {             // A quote may begin, end, or escape a quoted field.
            if (quoted && i + 1 < line.size() && line[i + 1] == '"') { // Detects doubled quotes.
                field += '"';        // Stores one literal quote in the field.
                ++i;                 // Skips the second quote because it was an escape.
            } else {                 // Handles a normal opening or closing quote.
                quoted = !quoted;    // Changes whether subsequent commas are protected.
            }
        } else if (ch == ',' && !quoted) { // A comma outside quotes ends the current field.
            fields.push_back(field); // Saves the completed field.
            field.clear();           // Starts an empty field for the next CSV column.
        } else {                     // Handles ordinary field characters.
            field += ch;             // Adds the character to the current field.
        }
    }
    fields.push_back(field);         // Saves the final field, including an empty final field.
    return fields;                   // Returns all parsed CSV columns in their original order.
}

// Escapes apostrophes and backslashes before a CSV text value is placed in SQL.
string sqlQuote(const string& value) {
    string escaped;                  // Holds the safely escaped value.
    for (char ch : value) {          // Visits each character in the original value.
        if (ch == '\\' || ch == '\'') escaped += '\\'; // Escapes MySQL special characters.
        escaped += ch;               // Copies the original character after any escape.
    }
    return "'" + escaped + "'";      // Surrounds the escaped value with SQL string quotes.
}

// Converts the faculty CSV's M/D/YYYY or MM/DD/YYYY date into MySQL YYYY-MM-DD format.
string normalizeDate(const string& value) {
    stringstream input(value);       // Creates a stream for splitting the date components.
    string month, day, year;         // Stores the three date components as text.
    if (!getline(input, month, '/') || !getline(input, day, '/') || !getline(input, year)) {
        throw runtime_error("Invalid date in faculty.csv: " + value); // Rejects malformed dates.
    }
    if (month.size() == 1) month = "0" + month; // Pads one-digit months with a leading zero.
    if (day.size() == 1) day = "0" + day;       // Pads one-digit days with a leading zero.
    return year + "-" + month + "-" + day;     // Returns the MySQL date representation.
}

// Returns true when a database column must be emitted as an unquoted SQL number.
bool isNumericColumn(const string& column) {
    static const set<string> numeric = { // Lists numeric columns from the required table schemas.
        "CrsUnits", "OfferNo", "OffYear", "EnrGrade", "FacSalary", "StdGPA"
    };
    return numeric.count(column) != 0; // Tests whether the current column belongs to that set.
}

class MySqlFacade; // Forward declaration for the CSV loader.
void loadCsv(MySqlFacade& database, const string& table, const string& filename, const vector<string>& columns);

// MySQL Facade: database connection and SQL execution are hidden behind one public method.
class MySqlFacade {
private:
    sql::mysql::MySQL_Driver* driver; // Holds the Connector/C++ driver owned by the library.
    unique_ptr<sql::Connection> connection; // Owns the active connection and closes it automatically.

    // Prints a query result with headings, aligned values, and a returned-row count.
    void displayResult(sql::ResultSet* result) {
        unique_ptr<sql::ResultSetMetaData> metadata(result->getMetaData()); // Reads result metadata.
        int count = metadata->getColumnCount(); // Gets the number of columns in the result.
        vector<string> headings;      // Stores the visible result-column headings.
        vector<size_t> widths(count, 3); // Starts each column at a readable minimum width.
        for (int col = 1; col <= count; ++col) { // Visits each result column.
            headings.push_back(metadata->getColumnLabel(col)); // Saves the column label.
            widths[col - 1] = max(widths[col - 1], headings.back().size()); // Fits the heading.
        }
        vector<vector<string>> rows;  // Stores result values so column widths can be calculated.
        while (result->next()) {      // Reads each row returned by MySQL.
            vector<string> row;       // Stores the cells in the current row.
            for (int col = 1; col <= count; ++col) { // Reads every cell in the current row.
                string value = result->isNull(col) ? "NULL" : result->getString(col); // Preserves SQL NULL visibly.
                row.push_back(value); // Saves the current cell text.
                widths[col - 1] = max(widths[col - 1], value.size()); // Widens the column when needed.
            }
            rows.push_back(row);      // Saves the complete row for formatted output.
        }
        auto separator = [&]() {      // Defines a reusable horizontal-border printer.
            for (size_t width : widths) cout << '+' << string(width + 2, '-'); // Prints each column border.
            cout << "+\n";            // Ends the horizontal border.
        };
        separator();                  // Prints the table's top border.
        for (int col = 0; col < count; ++col) cout << "| " << left << setw(widths[col]) << headings[col] << ' '; // Prints headings.
        cout << "|\n";                // Ends the heading row.
        separator();                  // Separates the heading row from the data rows.
        for (const auto& row : rows) { // Visits every saved result row.
            for (int col = 0; col < count; ++col) cout << "| " << left << setw(widths[col]) << row[col] << ' '; // Prints cells.
            cout << "|\n";            // Ends the current data row.
        }
        separator();                  // Prints the table's bottom border.
        cout << rows.size() << " row(s) returned.\n"; // Reports how many rows were displayed.
    }

public:
    // Opens the connection during construction; connection details remain private to the Facade.
    MySqlFacade(const string& username, const string& password) : driver(nullptr) {
        driver = sql::mysql::get_mysql_driver_instance(); // Obtains the shared MySQL driver.
        connection.reset(driver->connect("tcp://mysql.eecs.ku.edu:3306", username, password)); // Connects to EECS MySQL.
        connection->setSchema(username); // Selects the student's database, whose name matches the username.
    }

    // The Facade's only public database operation accepts one SQL command string.
    void sqlCommand(string command) {
        unique_ptr<sql::Statement> statement(connection->createStatement()); // Creates a statement for this command.
        bool returnsRows = statement->execute(command); // Executes DDL, DML, or SELECT through one interface.
        if (returnsRows) {            // Checks whether MySQL produced a result set.
            unique_ptr<sql::ResultSet> result(statement->getResultSet()); // Takes ownership of the query result.
            displayResult(result.get()); // Prints SELECT results in a readable table.
        } else {                      // Handles commands that do not return rows.
            cout << "SQL command completed. Affected rows: " << statement->getUpdateCount() << '\n'; // Reports DML/DDL completion.
        }
    }
};

// Loads one CSV file and inserts each data row using the supplied table-column order.
void loadCsv(MySqlFacade& database, const string& table, const string& filename, const vector<string>& columns) {
    ifstream file(filename);         // Opens the requested CSV file for reading.
    if (!file.is_open()) {           // Checks whether the file could be opened.
        throw runtime_error("Could not open " + filename + ". Place it beside Assignment8."); // Reports missing input.
    }
    string line;                     // Stores one CSV record at a time.
    if (!getline(file, line)) {      // Reads and discards the CSV header row.
        throw runtime_error(filename + " is empty."); // Rejects a file without a header.
    }
    size_t rowNumber = 1;            // Tracks the current CSV row for useful error messages.
    while (getline(file, line)) {    // Reads each remaining data record.
        if (!line.empty() && line.back() == '\r') line.pop_back(); // Removes a Windows carriage return.
        ++rowNumber;                 // Advances the CSV row number.
        if (line.empty()) continue;  // Skips blank lines rather than inserting empty records.
        vector<string> values = parseCsvLine(line); // Parses fields while preserving quoted commas.
        if (values.size() != columns.size()) { // Verifies that CSV and schema column counts agree.
            throw runtime_error(filename + " row " + to_string(rowNumber) + " has the wrong number of fields.");
        }
        string sql = "INSERT INTO " + table + " ("; // Begins an explicit-column INSERT statement.
        for (size_t i = 0; i < columns.size(); ++i) { // Adds each destination column name.
            if (i) sql += ", ";      // Separates column names after the first one.
            sql += columns[i];       // Appends the current trusted schema column name.
        }
        sql += ") VALUES (";         // Begins the value list for this row.
        for (size_t i = 0; i < values.size(); ++i) { // Converts each CSV field to an SQL value.
            if (i) sql += ", ";      // Separates values after the first one.
            const string& column = columns[i]; // Reads the matching destination column name.
            const string& value = values[i];    // Reads the current CSV field value.
            if (value.empty()) {     // Treats empty CSV cells as SQL NULL.
                sql += "NULL";       // Emits the SQL NULL keyword without quotes.
            } else if (column == "FacHireDate") { // Handles the faculty date format specially.
                sql += sqlQuote(normalizeDate(value)); // Inserts the normalized date as a quoted value.
            } else if (isNumericColumn(column)) { // Handles integer and decimal database fields.
                sql += value;        // Emits the numeric value without SQL string quotes.
            } else {                 // Handles CHAR and VARCHAR fields.
                sql += sqlQuote(value); // Escapes and quotes the text value.
            }
        }
        sql += ")";                  // Completes the INSERT statement.
        database.sqlCommand(sql); // Sends this row's INSERT through the Facade interface.
    }
}


// Creates the required schema, then loads the supplied CSV records into each table.
void createTablesAndLoad(MySqlFacade& database) {
    cout << "\nCreating Assignment 8 tables...\n"; // Announces the schema setup phase.
    database.sqlCommand("SET FOREIGN_KEY_CHECKS=0"); // Temporarily disables constraints during cleanup.
    database.sqlCommand("DROP TABLE IF EXISTS Enrollment"); // Drops the dependent table first for repeatable runs.
    database.sqlCommand("DROP TABLE IF EXISTS Offering"); // Drops offerings before their related base tables.
    database.sqlCommand("DROP TABLE IF EXISTS Course"); // Removes the prior course table if it exists.
    database.sqlCommand("DROP TABLE IF EXISTS Faculty"); // Removes the prior faculty table if it exists.
    database.sqlCommand("DROP TABLE IF EXISTS Student"); // Removes the prior student table if it exists.
    database.sqlCommand("SET FOREIGN_KEY_CHECKS=1"); // Restores foreign-key checking after cleanup.
    database.sqlCommand("CREATE TABLE Course (CourseNo CHAR(6), CrsDesc VARCHAR(50), CrsUnits INTEGER, PRIMARY KEY (CourseNo))"); // Creates Course as specified.
    database.sqlCommand("CREATE TABLE Enrollment (OfferNo INTEGER, StdNo CHAR(11), EnrGrade DECIMAL(3,2), PRIMARY KEY (OfferNo, StdNo))"); // Creates Enrollment as specified.
    database.sqlCommand("CREATE TABLE Faculty (FacNo CHAR(11), FacFirstName VARCHAR(30), FacLastName VARCHAR(30), FacCity VARCHAR(30), FacState CHAR(2), FacDept CHAR(10), FacRank CHAR(4), FacSalary DECIMAL(10,2), FacSupervisor CHAR(11), FacHireDate DATE, FacZipCode CHAR(10), PRIMARY KEY (FacNo))"); // Creates Faculty as specified.
    database.sqlCommand("CREATE TABLE Offering (OfferNo INTEGER, CourseNo CHAR(6), OffTerm CHAR(6), OffYear INTEGER, OffLocation VARCHAR(30), OffTime VARCHAR(10), FacNo CHAR(11), OffDays CHAR(6) DEFAULT 'MW', PRIMARY KEY (OfferNo))"); // Creates Offering as specified.
    database.sqlCommand("CREATE TABLE Student (StdNo CHAR(11), StdFirstName VARCHAR(50), StdLastName VARCHAR(50), StdCity VARCHAR(50), StdState CHAR(2), StdZip CHAR(10), StdMajor CHAR(6), StdClass CHAR(6), StdGPA DECIMAL(3,2) DEFAULT 0, PRIMARY KEY (StdNo))"); // Creates Student as specified.
    cout << "\nLoading CSV data...\n"; // Announces the CSV import phase.
    loadCsv(database, "Course", "course.csv", {"CourseNo", "CrsDesc", "CrsUnits"}); // Loads seven course records.
    loadCsv(database, "Enrollment", "enrollment.csv", {"OfferNo", "StdNo", "EnrGrade"}); // Loads 38 enrollment records.
    loadCsv(database, "Faculty", "faculty.csv", {"FacNo", "FacFirstName", "FacLastName", "FacCity", "FacState", "FacDept", "FacRank", "FacSalary", "FacSupervisor", "FacHireDate", "FacZipCode"}); // Loads six faculty records.
    loadCsv(database, "Offering", "offering.csv", {"OfferNo", "CourseNo", "OffTerm", "OffYear", "OffLocation", "OffTime", "FacNo", "OffDays"}); // Loads 13 offering records.
    loadCsv(database, "Student", "student.csv", {"StdNo", "StdFirstName", "StdLastName", "StdCity", "StdState", "StdZip", "StdMajor", "StdClass", "StdGPA"}); // Loads 11 student records.
    cout << "All five tables were created and populated from CSV files.\n"; // Confirms successful import.
}

// Executes the twelve query/update operations represented in the supplied Assignment 7 program.
void runAssignmentQueries(MySqlFacade& database) {
    cout << "\nRunning Assignment 7 query tasks using Assignment 8 tables...\n"; // Announces the query phase.
    cout << "\n1. Retrieve all student information for major IS.\n"; // Labels query one.
    database.sqlCommand("SELECT * FROM Student WHERE StdMajor='IS'"); // Runs query one.
    cout << "\n2. Student numbers for students enrolled in more than two courses.\n"; // Labels query two.
    database.sqlCommand("SELECT StdNo FROM Enrollment GROUP BY StdNo HAVING COUNT(DISTINCT OfferNo)>2"); // Runs query two.
    cout << "\n3. Faculty hired on or before December 31, 2010 (the supplied program's 2025 cutoff).\n"; // Labels query three.
    database.sqlCommand("SELECT FacFirstName, FacLastName FROM Faculty WHERE FacHireDate <= '2010-12-31'"); // Runs query three.
    cout << "\n4. Course numbers offered in Summer 2020.\n"; // Labels query four.
    database.sqlCommand("SELECT CourseNo FROM Offering WHERE OffTerm='SUMMER' AND OffYear=2020"); // Runs query four.
    cout << "\n5. Faculty in ZIP code 98114.\n"; // Labels query five.
    database.sqlCommand("SELECT FacFirstName, FacLastName FROM Faculty WHERE FacZipCode LIKE '98114%'"); // Runs query five.
    cout << "\n6. Second-highest distinct student GPA.\n"; // Labels query six.
    database.sqlCommand("SELECT DISTINCT StdGPA FROM Student ORDER BY StdGPA DESC LIMIT 1 OFFSET 1"); // Runs query six.
    cout << "\n7. Names appearing in both Student and Faculty.\n"; // Labels query seven.
    database.sqlCommand("SELECT DISTINCT s.StdFirstName AS FirstName, s.StdLastName AS LastName FROM Student s INNER JOIN Faculty f ON s.StdFirstName=f.FacFirstName AND s.StdLastName=f.FacLastName"); // Runs query seven.
    cout << "\n8. Student number, names, and count of enrolled courses.\n"; // Labels query eight.
    database.sqlCommand("SELECT s.StdNo,s.StdFirstName,s.StdLastName,COUNT(e.OfferNo) AS SelectedCourses FROM Student s LEFT JOIN Enrollment e ON s.StdNo=e.StdNo GROUP BY s.StdNo,s.StdFirstName,s.StdLastName ORDER BY s.StdNo"); // Runs query eight.
    cout << "\n9. Top three highest-paid faculty and salaries.\n"; // Labels query nine.
    database.sqlCommand("SELECT FacFirstName,FacLastName,FacSalary FROM Faculty ORDER BY FacSalary DESC LIMIT 3"); // Runs query nine.
    cout << "\n10. Insert Alice Smith and display the updated Student table.\n"; // Labels query ten.
    database.sqlCommand("INSERT INTO Student (StdNo,StdFirstName,StdLastName,StdCity,StdState,StdZip,StdMajor,StdClass,StdGPA) VALUES ('888-88-8888','ALICE','SMITH','TOPEKA','KS','66610-1234','CS','JR',3.85)"); // Inserts Alice as in the supplied Assignment 7 code.
    database.sqlCommand("SELECT * FROM Student"); // Displays the updated Student table.
    cout << "\n11. Students with no enrollment rows.\n"; // Labels query eleven.
    database.sqlCommand("SELECT s.* FROM Student s LEFT JOIN Enrollment e ON s.StdNo=e.StdNo WHERE e.StdNo IS NULL"); // Runs query eleven.
    cout << "\n12. Update Bob Norbert's location and display the Student table.\n"; // Labels query twelve.
    database.sqlCommand("UPDATE Student SET StdCity='OVERLAND PARK',StdState='KS',StdZip='66212' WHERE StdFirstName='BOB' AND StdLastName='NORBERT'"); // Updates Bob as in the supplied program.
    database.sqlCommand("SELECT * FROM Student"); // Displays the updated Student table.
}

// Program entry point: obtains credentials, connects, loads data, and runs the SQL tasks.
int main() {
    string username;                 // Stores the EECS MySQL username and database name.
    string password;                 // Stores the EECS MySQL password.
    cout << "Enter EECS MySQL username/database name: "; // Requests the database identifier.
    getline(cin, username);           // Reads the complete username line.
    cout << "Enter MySQL password: "; // Requests the password without embedding it in source code.
    getline(cin, password);           // Reads the password; console input is not masked by this version.
    try {                             // Begins handling connection, SQL, and file errors.
        MySqlFacade database(username, password); // Constructs the Facade and opens the MySQL connection.
        createTablesAndLoad(database); // Creates tables and loads all five CSV files.
        runAssignmentQueries(database); // Executes the twelve query/update operations.
    } catch (sql::SQLException& error) { // Handles MySQL Connector/C++ exceptions.
        cerr << "MySQL error: " << error.what() << " (code " << error.getErrorCode() << ")\n"; // Reports database diagnostics.
        return 1;                     // Returns failure to the operating system.
    } catch (const exception& error) { // Handles file, parsing, and other standard exceptions.
        cerr << "Program error: " << error.what() << '\n'; // Reports the detected problem.
        return 1;                     // Returns failure to the operating system.
    }
    return 0;                         // Reports successful completion.
}
