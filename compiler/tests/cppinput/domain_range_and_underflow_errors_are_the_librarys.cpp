// cppinput: C++'s domain_error, range_error and underflow_error (<stdexcept>) are the library's DomainError (a
// LogicError), RangeError and UnderflowError (RuntimeErrors), thrown with a message and caught by their own class or
// a base's. As Imath's ImathMatrix.h throws `std::domain_error ("Cannot invert singular matrix.")` from inverse().
#include <stdexcept>
#include <string>

static int classify(int i)
{
	try
	{
		if (i == 0) throw std::domain_error("Cannot invert singular matrix.");
		if (i == 1) throw std::range_error("too wide");
		if (i == 2) throw std::underflow_error("too small");
		return 0;
	}
	catch (const std::logic_error& e)
	{
		return std::string(e.what()) == "Cannot invert singular matrix." ? 1 : 10;
	}
	catch (const std::underflow_error&)
	{
		return 3;
	}
	catch (const std::runtime_error& e)
	{
		return std::string(e.what()) == "too wide" ? 2 : 20;
	}
}

int main()
{
	int failures = 0;
	if (classify(0) != 1) ++failures;
	if (classify(1) != 2) ++failures;
	if (classify(2) != 3) ++failures;
	if (classify(3) != 0) ++failures;
	return failures;
}
