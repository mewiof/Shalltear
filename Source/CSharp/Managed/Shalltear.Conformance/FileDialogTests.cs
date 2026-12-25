using Shalltear.Interop;

namespace Shalltear.Conformance;

static class FileDialogTests {
	[ConformanceTest]
	internal static void DescKeepsItsFilters() {
		using FileDialogFilter pictures = new();
		pictures.Name = "Pictures";
		pictures.Extensions = ["png", "jpg"];
		using FileDialogFilter all = new();
		all.Name = "All Files";
		using FileDialogDesc desc = new();
		desc.Title = "Choose Pictures";
		desc.Filters = [pictures, all];
		desc.Folder = "C:/Art";
		desc.FileName = "avatar.png";
		desc.Multiple = true;
		Check.Equal("Choose Pictures", desc.Title);
		Check.Equal("C:/Art", desc.Folder);
		Check.Equal("avatar.png", desc.FileName);
		Check.True(desc.Multiple, "multiple");
		Check.True(desc.Window is null, "no window");
		Check.Equal(2, desc.Filters.Length);
		Check.Equal("Pictures", desc.Filters[0].Name);
		Check.Equal("png|jpg", string.Join("|", desc.Filters[0].Extensions));
		Check.Equal(0, desc.Filters[1].Extensions.Length);
	}
}

static class FileDialogProbe {
	[ConformanceTest]
	internal static void Shows() {
		if (!WindowSystem.IsInitialized) {
			BindingProbe.Record("no windows");
			return;
		}
		using FileDialogFilter levels = new() { Name = "Levels", Extensions = ["lvl"] };
		using FileDialogDesc desc = new() { Title = "Choose Levels", Filters = [levels], Multiple = true };
		BindingProbe.Record("shown " + FileDialogs.ShowOpen(desc, paths => BindingProbe.Record("chosen " + string.Join("|", paths))));
		BindingProbe.Record("another " + FileDialogs.ShowSave(desc, null));
	}
}
