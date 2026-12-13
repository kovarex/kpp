// A source file's own declaration of a function that the program defines nowhere with its parameters goes also where
// the file names the function before it: C++'s calls there see the declarations before them only, and in kpp the
// file's calls would see it beside the file's own function of the name. Blender's makesrna writes, after the calls of
// each function its generated file calls, "Repeated prototypes to detect errors": rna_action_gen.cc calls the static
// `ActionSlot *rna_ActionSlot_duplicate(ID *action_id, const ActionSlot *self)` of the rna_action.cc it includes, and
// then declares `ActionSlot *rna_ActionSlot_duplicate(ID *_selfid, ActionSlot *_self);`, which the calls took better.
// A comment or a string after it that spells the name names no function (rna_ui_gen.cc's `func->identifier =
// "template_modifiers"_ustr;` after its declaration of template_modifiers).
static int duplicate(int *owner, const int *self)
{
	return *owner + *self;
}

int duplicate_func(int *owner, int *self)
{
	return duplicate(owner, self);
}

/* Repeated prototypes to detect errors */

int duplicate(int *owner, int *self);

/* the identifier of duplicate's wrapper */
static const char *identifier = "duplicate";

int main()
{
	int owner = 40, self = 2;
	return duplicate_func(&owner, &self) == 42 && identifier[0] == 'd' ? 0 : 1;
}
